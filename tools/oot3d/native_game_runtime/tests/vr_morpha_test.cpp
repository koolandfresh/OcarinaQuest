#include "../oot3d_vr_morpha.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace Oot3dA32Window::Morpha;

namespace {
constexpr uint32_t Core = 0x1000, Play = 0x4000;
struct ArenaMemory {
    std::array<uint8_t, 0xC000> data{};
    bool Read8(uint32_t a, uint8_t *v) const { *v = data.at(a); return true; }
    bool Read16(uint32_t a, uint16_t *v) const { std::memcpy(v, &data.at(a), 2); return true; }
    bool Read32(uint32_t a, uint32_t *v) const { std::memcpy(v, &data.at(a), 4); return true; }
    void Write16(uint32_t a, uint16_t v) { std::memcpy(&data.at(a), &v, 2); }
    void Write32(uint32_t a, uint32_t v) { std::memcpy(&data.at(a), &v, 4); }
    uint16_t timer(int offset) const { uint16_t t; Read16(Core + offset, &t); return t; }
    float pos(int offset) const { uint32_t p; Read32(Core + offset, &p); return std::bit_cast<float>(p); }
    void land(float x, float z) {
        Write32(Core + 0x28, std::bit_cast<uint32_t>(x));
        Write32(Core + 0x2C, std::bit_cast<uint32_t>(10.0F));
        Write32(Core + 0x30, std::bit_cast<uint32_t>(z));
    }
    ArenaMemory() {
        Write16(Play + 0x104, Arena);
        data[Core + 0xB7] = 24;
        Write16(Core + 0x1B0, 5);
        Write16(Core + 0x1D6, 45);
        Write16(Core + 0x1B8, 15);
        land(480, 0);
    }
};
}

int main() {
    for (float edge : {450.f, -450.f, 270.f, -270.f, 90.f, -90.f, 0.f})
        assert(Dry(edge, 180) == (std::abs(edge) == 450));
    for (float x : {450.f, -450.f, 180.f, -180.f, 90.5f, -269.5f}) {
        ArenaMemory m;
        Pull pull;
        m.Write32(Core + 4, 0x2000);
        pull.Update(m, Core, Play);
        assert(!pull.remaining && m.timer(0x1D6) == 45);
        m.Write32(Core + 4, 0);
        m.Write16(Core + 0x1D6, 30);
        m.Write16(Core + 0x1B8, 0);
        m.land(0, 0);
        pull.Update(m, Core, Play);
        assert(!pull.remaining && m.timer(0x1D6) == 30);
        m.land(x, -180);
        bool shook = false;
        for (int t = 0; t < 90; ++t) {
            pull.Update(m, Core, Play);
            assert(pull.remaining == 89 - t);
            assert(m.timer(0x1D6) == 2 && m.timer(0x1D8) == 3 && m.timer(0x1B8) == 0);
            assert(Dry(m.pos(0x28), m.pos(0x30)));
            if (t < 75) assert(m.pos(0x28) == x && m.pos(0x30) == -180);
            shook |= m.pos(0x28) != x || m.pos(0x30) != -180;
            m.Write16(Core + 0x1D6, 1);
            m.Write16(Core + 0x1D8, 2);
        }
        assert(shook && m.pos(0x28) == x && m.pos(0x30) == -180);
        pull.Update(m, Core, Play);
        assert(!pull.core && m.timer(0x1D6) == 1);
    }
    for (int event = 0; event < 6; ++event) {
        ArenaMemory m;
        Pull pull;
        pull.Update(m, Core, Play);
        m.Write16(Core + 0x1D6, 1);
        switch (event) {
        case 0: m.Write16(Core + 0x1B6, 15); m.Write16(Core + 0x1D6, 38); break;
        case 1: m.Write16(Core + 0xFB8, 100); break;
        case 2: m.data[Core + 0xB7] = 0; break;
        case 3: m.Write16(Core + 0x1B0, 1); break;
        case 4: m.Write16(Play + 0x104, 9); break;
        case 5: m.Write16(Core + 0x1D6, 45); break;
        }
        const auto before = m.data;
        pull.Update(m, Core, Play);
        assert(!pull.core && m.data == before);
    }
    ArenaMemory m;
    m.Write32(Play + 0x7F68, 0x5000);
    m.Write32(Play + 0x7F6C, 0x8000);
    auto resolve = [&](uint32_t follows) {
        return SoundPosition(Play, follows, 42, [&](uint32_t a) { uint32_t v; m.Read32(a, &v); return v; });
    };
    for (auto tent : {0x5000U, 0x8000U}) {
        assert(resolve(tent + 0x1068) == 42);
        m.Write32(tent, 0x010900C4);
        assert(resolve(tent + 0x1068) == tent + 0xFA8);
        assert(resolve(tent + 0x28) == 42);
    }
    assert(resolve(0x57CF38) == 42);
    std::puts("Morpha pull, interruption, release and twin spout tests passed");
}
