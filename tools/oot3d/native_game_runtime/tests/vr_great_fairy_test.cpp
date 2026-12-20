#include "../oot3d_vr_great_fairy.h"
#include <array>
#include <cassert>
#include <cstring>

using namespace Oot3dA32Window;
struct Bus {
    uint16_t id = 11, turn = 0, pitch = 6000;
    uint32_t draw = 0x289aec;
    float scale = .035f;
    uint32_t fail = 0;
    static constexpr uint32_t Actor = 0x650000, Matrix = 0x660000;
    std::array<float,12> pose{1,0,0,100, 0,1,0,200, 0,0,1,300};
    bool Read16(uint32_t at, uint16_t* value) {
        switch (at-Actor) {
        case 0: *value = id; return true;
        case 0xbe: *value = turn; return true;
        case 0xd74: *value = pitch; return true;
        default: return false;
        }
    }
    bool Read32(uint32_t at, uint32_t* value) {
        if (at == Actor+0x140) *value = draw;
        else if (at == Actor+0xd48) *value = std::bit_cast<uint32_t>(scale);
        else return false;
        return true;
    }
    bool Read64(uint32_t at, uint64_t* value, uint32_t*) {
        assert(at >= Matrix && at <= Matrix+32 && at%16 == 0);
        std::memcpy(value, &pose.at((at-Matrix)/4), 8);
        return true;
    }
    bool Write64(uint32_t at, uint64_t value, uint32_t*) {
        if (at == fail) return false;
        assert(at >= Matrix && at <= Matrix+32 && at%16 == 0);
        std::memcpy(&pose.at((at-Matrix)/4), &value, 8);
        return true;
    }
    bool apply(int scene) { return ApplyGreatFairyGaze(*this, scene, Actor, Matrix); }
};
int main() {
    const auto identity = Bus{}.pose;
    for (int scene : {59,61}) {
        Bus b;
        assert(b.apply(scene));
        // Reference direction from the guest's own limb 14 callback at +1456 angle units.
        assert(std::abs(b.pose[0] - .99027282f) < .0001f);
        assert(std::abs(b.pose[4] - .13913935f) < .0001f);
        assert(b.pose[1] == -b.pose[4] && b.pose[0] == b.pose[5]);
        for (int i : {2,3,6,7,8,9,10,11}) assert(b.pose[i] == identity[i]);
        for (int yaw : {-900,900}) {
            Bus mid;
            mid.turn = uint16_t(yaw);
            assert(mid.apply(scene) && mid.pose[4] > 0 && mid.pose[4] < b.pose[4]);
        }
        for (auto invalid : {Bus{.id=12},Bus{.turn=3000},Bus{.pitch=0},Bus{.pitch=0xffff},
                             Bus{.draw=0x28a99c},Bus{.scale=.033f},Bus{.fail=Bus::Matrix+32}})
            assert(!invalid.apply(scene) && invalid.pose == identity);
    }
    Bus other;
    assert(!other.apply(60) && other.pose == identity);
}
