#pragma once
#include <cstdint>
#include <initializer_list>

namespace Oot3dA32Window::Randomizer {
// Only ordinary spawns in EUR rooms that already preload this actor's object.
// No switch-bound Wolfos, invisible or elemental Keese, or encounter controllers.
// Keep species, collision, actor count, coordinates and native room-clear ownership.
struct Encounter {
    uint8_t Mq, Scene;
    uint16_t Id;
    int16_t X, Y, Z;
    uint16_t Params;
    uint8_t Count;
};
inline constexpr Encounter Encounters[] = {
    {0, 1, 0x13, 2542, 47, 632, 0x3, 6}, // ddan_11
    {0, 1, 0x13, 2556, 47, 632, 0x3, 6}, // ddan_11
    {0, 1, 0x13, 2572, 47, 632, 0x3, 6}, // ddan_11
    {0, 1, 0x13, 3482, 155, -966, 0x3, 20}, // ddan_1
    {0, 1, 0x13, 3638, 154, -906, 0x3, 20}, // ddan_1
    {0, 3, 0x1af, 74, 309, 389, 0xff00, 4}, // bmori1_0
    {0, 3, 0x1af, 161, 309, 393, 0xff00, 4}, // bmori1_0
    {0, 4, 0x13, 3279, 640, 326, 0x3, 9}, // hidan_21
    {0, 4, 0x13, 3280, 640, -321, 0x3, 9}, // hidan_21
    {0, 4, 0x13, 3335, 640, 326, 0x3, 9}, // hidan_21
    {0, 4, 0x13, 3337, 640, -320, 0x3, 9}, // hidan_21
    {0, 5, 0x13, -1236, 876, -247, 0x3, 14}, // mizusin_5
    {0, 5, 0x13, -1235, 878, -108, 0x3, 14}, // mizusin_5
    {0, 6, 0x13, -1096, 122, -557, 0x3, 11}, // jyasinzou_1
    {0, 6, 0x13, -1021, 122, -557, 0x3, 11}, // jyasinzou_1
    {0, 6, 0x13, -735, 151, -1037, 0x3, 19}, // jyasinzou_2
    {0, 6, 0x13, -665, 112, -1037, 0x3, 19}, // jyasinzou_2
    {0, 6, 0x13, -505, 122, -1038, 0x3, 19}, // jyasinzou_2
    {0, 6, 0x13, -414, 142, -1038, 0x3, 19}, // jyasinzou_2
    {0, 6, 0x1af, 444, 30, -780, 0xff00, 4}, // jyasinzou_14
    {0, 7, 0x13, -906, 138, -1004, 0x3, 6}, // hakadan_1
    {0, 7, 0x13, -680, 143, -1004, 0x3, 6}, // hakadan_1
    {0, 7, 0x13, 1082, -1002, 964, 0x3, 13}, // hakadan_14
    {0, 7, 0x13, 1083, -1002, 1215, 0x3, 13}, // hakadan_14
    {0, 7, 0x13, 4983, -968, 2714, 0x3, 13}, // hakadan_16
    {0, 7, 0x13, 5089, -975, 1553, 0x3, 13}, // hakadan_16
    {0, 7, 0x13, 5694, -934, 2520, 0x3, 13}, // hakadan_16
    {0, 8, 0x13, 231, 122, -1022, 0x3, 6}, // hakadan_ch_5
    {0, 8, 0x13, 260, 57, -1263, 0x3, 6}, // hakadan_ch_5
    {0, 8, 0x13, 434, 110, -1268, 0x3, 6}, // hakadan_ch_5
    {0, 8, 0x13, 503, 66, -1078, 0x3, 6}, // hakadan_ch_5
    {0, 9, 0x13, 1099, 17, 669, 0x3, 29}, // ice_doukutu_11
    {0, 9, 0x13, 1216, 68, 671, 0x3, 29}, // ice_doukutu_11
    {0, 9, 0x13, 1461, -41, 412, 0x3, 29}, // ice_doukutu_11
    {1, 0, 0x13, -2045, -700, 97, 0x3, 37}, // ydan_7_dd
    {1, 0, 0x13, -2019, -501, 1225, 0x3, 12}, // ydan_6_dd
    {1, 0, 0x13, -1961, -701, 10, 0x3, 37}, // ydan_7_dd
    {1, 0, 0x13, -1958, -700, 185, 0x3, 37}, // ydan_7_dd
    {1, 0, 0x13, -1874, -700, 95, 0x3, 37}, // ydan_7_dd
    {1, 0, 0x13, -472, 860, -40, 0x3, 36}, // ydan_0_dd
    {1, 0, 0x13, -54, 262, -397, 0x3, 36}, // ydan_0_dd
    {1, 1, 0x13, 3088, 591, -601, 0x3, 12}, // ddan_12_dd
    {1, 1, 0x13, 3357, 499, -1084, 0x3, 12}, // ddan_12_dd
    {1, 1, 0x13, 3615, 581, -264, 0x3, 21}, // ddan_10_dd
    {1, 1, 0x13, 4087, 639, -250, 0x3, 21}, // ddan_10_dd
    {1, 1, 0x13, 4112, 583, -396, 0x3, 21}, // ddan_10_dd
    {1, 3, 0x1af, 0, 467, -3340, 0xff00, 12}, // bmori1_6_dd
    {1, 3, 0x1af, 250, 467, -3340, 0xff00, 12}, // bmori1_6_dd
    {1, 4, 0x13, 202, 64, -6, 0x3, 4}, // hidan_15_dd
    {1, 6, 0x13, -1806, 188, -925, 0x3, 15}, // jyasinzou_3_dd
    {1, 6, 0x13, -1742, 122, -555, 0x3, 15}, // jyasinzou_3_dd
    {1, 6, 0x13, -1571, -86, -1054, 0x3, 15}, // jyasinzou_3_dd
    {1, 6, 0x13, -1479, 81, -1138, 0x3, 15}, // jyasinzou_3_dd
    {1, 6, 0x13, -1328, 0, -902, 0x3, 15}, // jyasinzou_3_dd
    {1, 7, 0x13, -4456, -1328, -2686, 0x3, 13}, // hakadan_13_dd
    {1, 7, 0x13, -4443, -1317, -2339, 0x3, 13}, // hakadan_13_dd
    {1, 7, 0x13, -4207, -1238, -2336, 0x3, 13}, // hakadan_13_dd
    {1, 7, 0x13, -4160, -1333, -2685, 0x3, 13}, // hakadan_13_dd
    {1, 7, 0x13, 4983, -968, 2714, 0x3, 23}, // hakadan_16_dd
    {1, 7, 0x13, 5089, -975, 1553, 0x3, 23}, // hakadan_16_dd
    {1, 7, 0x13, 5694, -934, 2520, 0x3, 23}, // hakadan_16_dd
    {1, 9, 0x1af, -1563, 41, -956, 0xff01, 18}, // ice_doukutu_5_dd
    {1, 9, 0x1af, -1156, 61, -683, 0xff01, 18}, // ice_doukutu_5_dd
    {1, 9, 0x1af, 271, 0, -401, 0xff01, 19}, // ice_doukutu_3_dd
    {1, 9, 0x1af, 1241, -71, 117, 0xff00, 17}, // ice_doukutu_11_dd
    {1, 9, 0x1af, 1246, -71, 363, 0xff00, 17}, // ice_doukutu_11_dd
};

inline uint16_t Variant(uint32_t seed, const Encounter& a) {
    for (const auto& e : Encounters) {
        if (a.Mq != e.Mq || a.Scene != e.Scene || a.Id != e.Id || a.X != e.X ||
            a.Y != e.Y || a.Z != e.Z || a.Params != e.Params || a.Count != e.Count) continue;
        uint32_t state = seed ^ (uint32_t(a.Scene) << 24) ^ (uint32_t(a.Mq) << 23);
        for (const auto component : {a.X, a.Y, a.Z}) {
            state = (state ^ uint16_t(component)) * 16777619U;
            state ^= state >> 16;
        }
        if (a.Id == 0x1af) return uint16_t(0xff00U | (state & 1U));
        // Perching, flying, and Ice Keese. Keep fire out of torch puzzles.
        constexpr uint16_t variants[]{3, 2, 4};
        return variants[state % 3];
    }
    return a.Params;
}
} // namespace Oot3dA32Window::Randomizer
