// Standalone C++17. Optionally pass a stream of room fixtures on stdin.
// Each line contains a scene, layout, object and actor counts, followed by
// 16-bit object IDs and eight 16-bit words per native actor.
#include "../oot3d_vr_randomizer_enemies.h"
#include "../oot3d_vr_randomizer_code.h"
#include <cassert>
#include <iostream>
#include <set>
using namespace Oot3dA32Window::Randomizer;

struct Bus {
    static constexpr unsigned Objects = 32, Actors = 80;
    std::array<uint16_t, 840> w{};
    int fail = -1;
    bool Read16(uint32_t at, uint16_t* out) const {
        if (at % 2 || at / 2 >= w.size()) return false;
        *out = w[at/2];
        return true;
    }
    bool Read8(uint32_t at, uint8_t* out) const {
        if (at / 2 >= w.size()) return false;
        *out = uint8_t(w[at/2] >> (8*(at%2)));
        return true;
    }
    bool Read32(uint32_t at, uint32_t* out) const {
        uint16_t a, b;
        if (!Read16(at, &a) || !Read16(at+2, &b)) return false;
        *out = a | (uint32_t(b) << 16);
        return true;
    }
    bool Write16(uint32_t at, uint16_t v) {
        if (int(at) == fail || at % 2 || at / 2 >= w.size()) return false;
        w[at/2] = v;
        return true;
    }
    Bus(unsigned n, unsigned m) {
        w[0] = uint16_t(11 + 256*n);
        w[2] = Objects;
        w[4] = uint16_t(1 + 256*m);
        w[6] = Actors;
    }
};

int main() {
    using namespace Enemies;
    for (bool mq : {false,true}) {
        for (unsigned mask : {0U, EnemyShuffle, EnemySpecies, EnemyMask}) {
            for (unsigned other : {0U, MixedDoors, CrossDoors | MixedDoors | RegionalStart | RandomAge}) {
                const unsigned pool = DefaultPool | mask | other;
                unsigned out = 0;
                uint32_t seed = 0;
                const auto code = ShareCode({mq, pool}, 123456);
                assert(code.size() == 16 && !ReadCode(code, mq, seed, out));
                assert(out == pool && seed == 123456);
                assert((NextEnemies(pool) & ~EnemyMask) == (pool & ~EnemyMask));
                Rewards a{}, b{};
                assert(Generate({mq, pool}, seed, a) && Generate({mq, pool & ~EnemyMask}, seed, b));
                assert(a == b);
            }
        }
        for (unsigned mode : {EnemySpecies, EnemyMask}) {
            Rewards items{};
            assert(Progression::Validate({mq, mode}, 123456, items));
        }
    }
    assert(Lizard.params == 0xffff);
    for (unsigned roll = 0; roll < 64; ++roll) {
        assert(Form({0x37, 0x100, roll}) == 0x100 && Form({0x37, 2, roll}) == 2);
        assert(Form({0x13, 0x8003, roll}) == 0x8003);
        assert(Form({0xe, 0x10, roll}) == 0x10);
        const auto volley = Form({0xe, 0xff00, roll});
        assert(volley == 0x100 || volley == 0x200 || volley == 0x300);
        const auto sight = Form({0x8a, 0x501, roll});
        assert(sight == 0x401 || sight == 0x501 || sight == 0x601);
    }
    Bus wolf(1,2);
    wolf.w[16] = Wolf.object;
    wolf.w[40] = wolf.w[48] = Wolf.id;
    wolf.w[47] = wolf.w[55] = Wolf.params;
    Bus changed = wolf;
    assert(MixRoom(changed,0,0,3,123456,false) == 2);
    assert(changed.w[16] != Wolf.object && Object(changed.w[40]) == changed.w[16]);
    for (int i : {32,80,94,96,110}) {
        auto failed = wolf;
        failed.fail = i;
        if (changed.w[i/2] == wolf.w[i/2]) continue;
        assert(MixRoom(failed,0,0,3,123456,false) == 0 && failed.w == wolf.w);
    }
    wolf.w[55] = 0x1401;
    MixRoom(wolf,0,0,9,12,false);
    assert(wolf.w[16] == Wolf.object && wolf.w[48] == Wolf.id && wolf.w[55] == 0x1401);
    for (unsigned mode : {0x0500U,0x0501U,0x0600U,0x0601U,0xfffdU}) {
        Bus boss(1,1);
        boss.w[16] = Lizard.object;
        boss.w[40] = Lizard.id;
        boss.w[47] = uint16_t(mode);
        auto same = boss;
        assert(!MixRoom(boss,0,0,1,99,false) && boss.w == same.w);
    }
    unsigned scene, mq, n, m, total = 0, rooms = 0, touched = 0;
    std::set<uint16_t> source;
    while (std::cin >> scene >> mq >> n >> m) {
        assert(n <= 16 && m <= 96);
        Bus original(n,m);
        for (unsigned j = 0; j < n; ++j) assert(std::cin >> original.w[16+j]);
        for (unsigned j = 0; j < m*8; ++j) assert(std::cin >> original.w[40+j]);
        ++total;
        std::set<unsigned> seen;
        for (unsigned seed = 1; seed <= 64; ++seed) {
            auto a = original, b = original;
            const unsigned changed = MixRoom(a,0,0,scene,seed,mq);
            assert(MixRoom(b,0,0,scene,seed,mq)==changed && a.w == b.w);
            unsigned count = 0;
            for (unsigned j = 0; j < m; ++j) {
                const unsigned i = 40+j*8;
                for (unsigned k = 1; k <= 6; ++k) assert(a.w[i+k] == original.w[i+k]);
                if (a.w[i] == original.w[i] && a.w[i+7] == original.w[i+7]) continue;
                ++count;
                seen.insert(j);
                source.insert(original.w[i]);
                if (a.w[i] != original.w[i]) {
                    assert(Independent({original.w[i],original.w[i+7],0}));
                    assert(std::count(a.w.begin()+16,a.w.begin()+16+n,Object(a.w[i]))==1);
                }
                for (unsigned k = 0; k < n; ++k) {
                    if (original.w[16+k] != a.w[16+k])
                        assert(!Object(a.w[i]) || Object(a.w[i]) != original.w[16+k]);
                }
            }
            assert(count == changed);
        }
        if (!seen.empty()) { ++rooms; touched += unsigned(seen.size()); }
    }
    std::cout << total << " fixtures, " << rooms << " affected, " << touched << " spawns, actor IDs";
    for (auto id : source) std::cout << ' ' << std::hex << id;
    std::cout << '\n';
}
