// VR's pause panel's stone (oot3d_vr_stone.h)
#include "oot3d_vr_stone.h"

#include "oot3d_game_language.h"
#include "oot3d_menu_font.h"

#include <atomic>
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace Oot3dA32Window {
namespace {

struct Colour {
    float R, G, B;
};

// The file select's stones' colours (sampled from menu_file_select_parts00/01): body, veins, inlaid line
struct StoneLook {
    Colour Body, Vein, Inlay;
    uint32_t Seed;
};
constexpr std::array<StoneLook, static_cast<size_t>(VrStone::Count)> kLooks{{
    {{112, 134, 182}, {220, 230, 250}, {38, 62, 140}, 7},     // blue: Yes, Start
    {{180, 112, 116}, {245, 215, 215}, {130, 34, 52}, 8},     // red: No, Cancel
    {{182, 186, 156}, {240, 240, 225}, {40, 128, 60}, 9},     // green: Copy (pale stone, a green inlay)
    {{186, 136, 90}, {245, 215, 170}, {110, 62, 26}, 10},     // amber: Options
    {{190, 185, 150}, {150, 140, 104}, {120, 108, 70}, 11},   // cream: the file's slab
    {{132, 131, 194}, {210, 212, 250}, {70, 70, 150}, 12},    // violet: the chosen file's slab
    // the bosses' plaques (matched to challenge00's)
    {{92, 70, 40}, {230, 190, 90}, {40, 110, 60}, 40},        // Gohma
    {{96, 118, 112}, {200, 230, 220}, {40, 150, 140}, 41},    // King Dodongo
    {{122, 84, 160}, {225, 200, 245}, {80, 40, 120}, 42},     // Barinade
    {{96, 116, 96}, {200, 220, 190}, {40, 70, 45}, 43},       // Phantom Ganon
    {{210, 104, 40}, {255, 220, 120}, {150, 40, 20}, 44},     // Volvagia
    {{80, 140, 210}, {210, 240, 255}, {30, 80, 170}, 45},     // Morpha
    {{130, 132, 138}, {225, 228, 235}, {70, 72, 80}, 46},     // Bongo Bongo
    {{205, 90, 40}, {255, 215, 130}, {150, 40, 20}, 47},      // Twinrova (Koume's fire; Kotake's ice blended in)
    {{150, 152, 156}, {235, 236, 240}, {200, 60, 60}, 48},    // the Gauntlet (its inlay made a rainbow)
    {{188, 191, 198}, {246, 247, 250}, {96, 102, 116}, 12},   // grey: the new game pages' slab
}};
constexpr StoneLook kTwinrovaIce{{80, 130, 215}, {215, 240, 255}, {30, 70, 170}, 49};
// Sizes: buttons, tabs and plaques 512 x 160 (an edge of 44), slabs (cards, the panel) 512 x 512 (an edge of 40)
constexpr std::array<VrStoneTexture, static_cast<size_t>(VrStone::Count)> kTextures{{
    {"triaevum/host/stone/blue", 512, 160, 44.0F},  {"triaevum/host/stone/red", 512, 160, 44.0F},
    {"triaevum/host/stone/green", 512, 160, 44.0F}, {"triaevum/host/stone/amber", 512, 160, 44.0F},
    {"triaevum/host/stone/cream", 512, 512, 40.0F}, {"triaevum/host/stone/violet", 512, 512, 40.0F},
    {"triaevum/host/stone/gohma", 512, 160, 44.0F}, {"triaevum/host/stone/kingdodongo", 512, 160, 44.0F},
    {"triaevum/host/stone/barinade", 512, 160, 44.0F}, {"triaevum/host/stone/phantomganon", 512, 160, 44.0F},
    {"triaevum/host/stone/volvagia", 512, 160, 44.0F}, {"triaevum/host/stone/morpha", 512, 160, 44.0F},
    {"triaevum/host/stone/bongobongo", 512, 160, 44.0F}, {"triaevum/host/stone/twinrova", 512, 160, 44.0F},
    {"triaevum/host/stone/gauntlet", 512, 160, 44.0F},
    {"triaevum/host/stone/grey", 512, 512, 40.0F},
}};
// The bosses' portraits' files (in the Boss Challenge's order) and their names
constexpr const char *kPortraitFiles[9] = {"boss_goma.ctxb",    "boss_dodongo.ctxb",   "boss_varinade.ctxb",
                                           "boss_phantomeganon.ctxb", "boss_valvasia.ctxb", "boss_mofa.ctxb",
                                           "boss_bongobongo.ctxb", "boss_twinroba.ctxb", "boss_rush.ctxb"};
constexpr const char *kPortraitNames[9] = {"triaevum/host/boss/portrait0", "triaevum/host/boss/portrait1",
                                           "triaevum/host/boss/portrait2", "triaevum/host/boss/portrait3",
                                           "triaevum/host/boss/portrait4", "triaevum/host/boss/portrait5",
                                           "triaevum/host/boss/portrait6", "triaevum/host/boss/portrait7",
                                           "triaevum/host/boss/portrait8"};
bool gPortraits[9] = {};
bool gBossParts = false;
bool gFileSelectParts = false;   // kVrFileSelectParts read
std::vector<uint8_t> gVersionCards;   // VrVersionCardsAtlas
// The dungeon maps' floors: /menu/map/<folder>/<stem>.ctxb, each an atlas of the floor's room pieces (the game's
// map page places them from tables in code.bin; oot3d_vr_pause reads those)
struct DungeonFloorFile {
    const char *Folder, *Stem;
};
constexpr DungeonFloorFile kDungeonFloorFiles[] = {
    {"YDAN", "ydan_kaisou_f3"}, {"YDAN", "ydan_kaisou_f2"}, {"YDAN", "ydan_kaisou_f1"}, {"YDAN", "ydan_kaisou_b1"},
    {"YDAN", "ydan_kaisou_b2"}, {"DDAN", "ddan_kaisou_f2"}, {"DDAN", "ddan_kaisou_f1"}, {"bdan", "bdan_kaisou_f1"},
    {"bdan", "bdan_kaisou_b1"}, {"Bmori", "bmori_kaisou_f2"}, {"Bmori", "bmori_kaisou_f1"}, {"Bmori", "bmori_kaisou_b1"},
    {"Bmori", "bmori_kaisou_b2"}, {"HIDAN", "hidan_kaisou_f5"}, {"HIDAN", "hidan_kaisou_f4"},
    {"HIDAN", "hidan_kaisou_f3"}, {"HIDAN", "hidan_kaisou_f2"}, {"HIDAN", "hidan_kaisou_f1"},
    {"MIZUsin", "mizusin_kaisou_f3"}, {"MIZUsin", "mizusin_kaisou_f2"}, {"MIZUsin", "mizusin_kaisou_f1"},
    {"MIZUsin", "mizusin_kaisou_b1"}, {"jyasinzou", "jyasinzou_kaisou_f4"}, {"jyasinzou", "jyasinzou_kaisou_f3"},
    {"jyasinzou", "jyasinzou_kaisou_f2"}, {"jyasinzou", "jyasinzou_kaisou_f1"}, {"hakadan", "hakadan_kaisou_b1"},
    {"hakadan", "hakadan_kaisou_b2"}, {"hakadan", "hakadan_kaisou_b3"}, {"hakadan", "hakadan_kaisou_b4"},
    {"hakadan_ch", "hakadan_ch_kaisou_b1"}, {"hakadan_ch", "hakadan_ch_kaisou_b2"},
    {"hakadan_ch", "hakadan_ch_kaisou_b3"}, {"ice", "ice_kaisou_f1"},
};
constexpr size_t kDungeonFloorCount = sizeof(kDungeonFloorFiles) / sizeof(kDungeonFloorFiles[0]);
uint32_t gDungeonFloorSize[kDungeonFloorCount][2] = {};
std::string gDungeonFloorNames[kDungeonFloorCount];

uint32_t gBackdropWidth = 0U, gBackdropHeight = 0U;
std::atomic<bool> gStonesReady{false};

// Value noise: a random grid, smoothly interpolated; fbm: octaves of it
struct Noise {
    std::vector<float> Grid;
    int Cols = 0, Rows = 0;
    float Cell = 1.0F;
    Noise(int width, int height, float cell, std::mt19937 &random) : Cell(cell) {
        Cols = static_cast<int>(width / cell) + 3, Rows = static_cast<int>(height / cell) + 3;
        Grid.resize(static_cast<size_t>(Cols) * Rows);
        std::uniform_real_distribution<float> uniform(0.0F, 1.0F);
        for (auto &value : Grid) value = uniform(random);
    }
    float At(float x, float y) const {
        const float gx = x / Cell, gy = y / Cell;
        const int ix = static_cast<int>(gx), iy = static_cast<int>(gy);
        const float fx = gx - ix, fy = gy - iy;
        const float sx = fx * fx * (3.0F - 2.0F * fx), sy = fy * fy * (3.0F - 2.0F * fy);
        const auto g = [&](int cx, int cy) { return Grid[static_cast<size_t>(std::min(cy, Rows - 1)) * Cols + std::min(cx, Cols - 1)]; };
        const float a = g(ix, iy) + (g(ix + 1, iy) - g(ix, iy)) * sx;
        const float b = g(ix, iy + 1) + (g(ix + 1, iy + 1) - g(ix, iy + 1)) * sx;
        return a + (b - a) * sy;
    }
};

struct Fbm {
    std::vector<Noise> Octaves;
    Fbm(int width, int height, float cell, int count, std::mt19937 &random) {
        for (int index = 0; index < count; ++index) {
            Octaves.emplace_back(width, height, std::max(2.0F, cell), random);
            cell *= 0.5F;
        }
    }
    float At(float x, float y) const {
        float total = 0.0F, amplitude = 1.0F, norm = 0.0F;
        for (const auto &octave : Octaves) {
            total += amplitude * octave.At(x, y);
            norm += amplitude;
            amplitude *= 0.5F;
        }
        return total / norm;
    }
};

// One stone: veined marble, the chamfered outline's bevel lit from the top left, a dark edge, an inlaid line set in
std::vector<uint8_t> MakeStone(const StoneLook &look, uint32_t width, uint32_t height, float chamfer, float bevel,
                               float inset, float line, bool rainbow = false) {
    std::mt19937 random(look.Seed);
    const int w = static_cast<int>(width), h = static_cast<int>(height);
    const Fbm turbulence(w, h, 64.0F, 6, random), cloud(w, h, 32.0F, 5, random), grain(w, h, 6.0F, 2, random);
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4U);
    const float root2 = std::sqrt(2.0F);
    for (int py = 0; py < h; ++py) {
        for (int px = 0; px < w; ++px) {
            const float x = px + 0.5F, y = py + 0.5F;
            const float v = std::sin((x * 0.9F + y * 0.45F) / 26.0F + turbulence.At(x, y) * 9.0F);
            const float veins = std::pow(std::clamp(1.0F - std::fabs(v), 0.0F, 1.0F), 6.0F);
            const float c = cloud.At(x, y) - 0.5F, gr = grain.At(x, y) - 0.5F;
            float rgb[3] = {look.Body.R, look.Body.G, look.Body.B};
            const float vein[3] = {look.Vein.R, look.Vein.G, look.Vein.B};
            for (int i = 0; i < 3; ++i) {
                rgb[i] *= 1.0F + 0.22F * c + 0.08F * gr;
                rgb[i] = rgb[i] * (1.0F - 0.45F * veins) + vein[i] * 0.45F * veins;
            }
            // the distance inside the chamfered rectangle and the face it is nearest
            const float faces[8] = {y, x, w - x, h - y, (x + y - chamfer) / root2, (w - x + y - chamfer) / root2,
                                    (x + h - y - chamfer) / root2, (w - x + h - y - chamfer) / root2};
            constexpr float kShade[8] = {0.55F, 0.30F, -0.30F, -0.55F, 0.45F, 0.15F, -0.15F, -0.45F};
            int nearest = 0;
            for (int face = 1; face < 8; ++face)
                if (faces[face] < faces[nearest]) nearest = face;
            const float dist = faces[nearest];
            if (dist < bevel) for (auto &value : rgb) value *= 1.0F + kShade[nearest] * 0.9F;
            if (dist < 1.6F) for (auto &value : rgb) value *= 0.45F;
            const float inlayDistance = dist - inset;
            float inlay[3] = {look.Inlay.R, look.Inlay.G, look.Inlay.B};
            if (rainbow) {   // The Gauntlet's: the hue along the stone, red to violet
                const float hue = x / static_cast<float>(w) * 0.85F * 6.0F;
                const int sector = static_cast<int>(hue) % 6;
                const float f = hue - std::floor(hue), v = 242.0F, p = v * 0.2F, q = v * (1.0F - 0.8F * f),
                            t = v * (1.0F - 0.8F * (1.0F - f));
                const float rgbs[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
                for (int i = 0; i < 3; ++i) inlay[i] = rgbs[sector][i];
            }
            if (std::fabs(inlayDistance) < line * 0.5F)
                for (int i = 0; i < 3; ++i) rgb[i] = rgb[i] * 0.35F + inlay[i] * 0.65F;
            else if (inlayDistance < -line * 0.5F && inlayDistance > -line * 1.3F)
                for (auto &value : rgb) value *= 1.12F;
            uint8_t *texel = &out[(static_cast<size_t>(py) * w + px) * 4U];
            for (int i = 0; i < 3; ++i) texel[i] = static_cast<uint8_t>(std::clamp(rgb[i], 0.0F, 255.0F));
            texel[3] = static_cast<uint8_t>(std::clamp(dist * 1.5F, 0.0F, 1.0F) * 255.0F);
        }
    }
    return out;
}

// ETC1 (and ETC1A4: 8 alpha bytes before each block) in the 3DS's 8 x 8 tiles of four 4 x 4 blocks (upright)
void DecodeEtc1Block(uint64_t word, uint8_t out[4][4][3]) {
    static constexpr int kModifiers[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};
    const uint32_t hi = static_cast<uint32_t>(word >> 32U), lo = static_cast<uint32_t>(word);
    const bool flip = (hi & 1U) != 0U, diff = (hi & 2U) != 0U;
    const int t1 = static_cast<int>((hi >> 5U) & 7U), t2 = static_cast<int>((hi >> 2U) & 7U);
    int c1[3], c2[3];
    const auto ext4 = [](uint32_t v) { return static_cast<int>((v << 4U) | v); };
    const auto ext5 = [](uint32_t v) { return static_cast<int>((v << 3U) | (v >> 2U)); };
    if (diff) {
        const uint32_t r = (hi >> 27U) & 31U, g = (hi >> 19U) & 31U, b = (hi >> 11U) & 31U;
        const auto signed3 = [](uint32_t v) { return static_cast<int>(v >= 4U ? v - 8U : v); };
        const int dr = signed3((hi >> 24U) & 7U), dg = signed3((hi >> 16U) & 7U), db = signed3((hi >> 8U) & 7U);
        c1[0] = ext5(r), c1[1] = ext5(g), c1[2] = ext5(b);
        c2[0] = ext5(static_cast<uint32_t>(static_cast<int>(r) + dr) & 31U);
        c2[1] = ext5(static_cast<uint32_t>(static_cast<int>(g) + dg) & 31U);
        c2[2] = ext5(static_cast<uint32_t>(static_cast<int>(b) + db) & 31U);
    } else {
        c1[0] = ext4((hi >> 28U) & 15U), c1[1] = ext4((hi >> 20U) & 15U), c1[2] = ext4((hi >> 12U) & 15U);
        c2[0] = ext4((hi >> 24U) & 15U), c2[1] = ext4((hi >> 16U) & 15U), c2[2] = ext4((hi >> 8U) & 15U);
    }
    for (int x = 0; x < 4; ++x)
        for (int y = 0; y < 4; ++y) {
            const int i = x * 4 + y;
            const int lsb = (lo >> i) & 1, msb = (lo >> (i + 16)) & 1;
            const bool second = flip ? y >= 2 : x >= 2;
            const int *base = second ? c2 : c1;
            const int t = second ? t2 : t1;
            const int a = kModifiers[t][0], b = kModifiers[t][1];
            const int m = std::array<int, 4>{a, b, -a, -b}[(msb << 1) | lsb];
            for (int ch = 0; ch < 3; ++ch) out[y][x][ch] = static_cast<uint8_t>(std::clamp(base[ch] + m, 0, 255));
        }
}

// The uncompressed pictures (format 0x6752 RGBA, 0x6754 RGB; the pixel type at +0x32: 0x8033 RGBA4444, 0x8034
// RGBA5551, 0x8363 RGB565, 0x1401 bytes): 8 x 8 tiles in rows, the texels in a tile in Morton order, y from the top
bool DecodeCtxbUncompressed(const std::vector<uint8_t> &file, uint32_t *width, uint32_t *height, std::vector<uint8_t> *rgba) {
    const auto u16 = [&](size_t at) { return static_cast<uint32_t>(file[at] | file[at + 1] << 8); };
    const auto u32 = [&](size_t at) { return u16(at) | u16(at + 2) << 16; };
    const uint32_t dataOffset = u32(0x14), w = u16(0x2C), h = u16(0x2E), format = u16(0x30), type = u16(0x32);
    if ((format != 0x6752U && format != 0x6754U) || w == 0U || h == 0U || w % 8U || h % 8U || w > 1024U || h > 1024U)
        return false;
    const uint32_t bytes = type == 0x1401U ? (format == 0x6752U ? 4U : 3U)
                           : type == 0x8033U || type == 0x8034U || type == 0x8363U ? 2U : 0U;
    if (bytes == 0U) return false;
    if (dataOffset > file.size() || file.size() - dataOffset < static_cast<size_t>(w) * h * bytes) return false;
    rgba->assign(static_cast<size_t>(w) * h * 4U, 0);
    const auto morton = [](uint32_t x, uint32_t y) {
        uint32_t m = 0U;
        for (uint32_t bit = 0; bit < 3U; ++bit) m |= ((x >> bit) & 1U) << (2U * bit) | ((y >> bit) & 1U) << (2U * bit + 1U);
        return m;
    };
    for (uint32_t ty = 0; ty < h / 8U; ++ty)
        for (uint32_t tx = 0; tx < w / 8U; ++tx)
            for (uint32_t y = 0; y < 8U; ++y)
                for (uint32_t x = 0; x < 8U; ++x) {
                    const uint8_t *in = &file[dataOffset + ((ty * (w / 8U) + tx) * 64U + morton(x, y)) * bytes];
                    uint8_t *texel = &(*rgba)[(static_cast<size_t>(ty * 8U + y) * w + tx * 8U + x) * 4U];
                    const uint32_t v = static_cast<uint32_t>(in[0] | (bytes > 1U ? in[1] << 8 : 0));
                    switch (bytes == 2U ? type : 0U) {
                    case 0x8033U:
                        texel[0] = static_cast<uint8_t>((v >> 12 & 15U) * 17U), texel[1] = static_cast<uint8_t>((v >> 8 & 15U) * 17U);
                        texel[2] = static_cast<uint8_t>((v >> 4 & 15U) * 17U), texel[3] = static_cast<uint8_t>((v & 15U) * 17U);
                        break;
                    case 0x8034U:
                        texel[0] = static_cast<uint8_t>((v >> 11 & 31U) << 3 | (v >> 13 & 7U));
                        texel[1] = static_cast<uint8_t>((v >> 6 & 31U) << 3 | (v >> 8 & 7U));
                        texel[2] = static_cast<uint8_t>((v >> 1 & 31U) << 3 | (v >> 3 & 7U));
                        texel[3] = (v & 1U) != 0U ? 255U : 0U;
                        break;
                    case 0x8363U:
                        texel[0] = static_cast<uint8_t>((v >> 11 & 31U) << 3), texel[1] = static_cast<uint8_t>((v >> 5 & 63U) << 2);
                        texel[2] = static_cast<uint8_t>((v & 31U) << 3), texel[3] = 255U;
                        break;
                    default:   // Bytes: stored A B G R / B G R
                        if (bytes == 4U) texel[0] = in[3], texel[1] = in[2], texel[2] = in[1], texel[3] = in[0];
                        else texel[0] = in[2], texel[1] = in[1], texel[2] = in[0], texel[3] = 255U;
                        break;
                    }
                }
    *width = w, *height = h;
    return true;
}

bool DecodeCtxb(const std::vector<uint8_t> &file, uint32_t *width, uint32_t *height, std::vector<uint8_t> *rgba) {
    const auto u16 = [&](size_t at) { return static_cast<uint32_t>(file[at] | file[at + 1] << 8); };
    const auto u32 = [&](size_t at) { return u16(at) | u16(at + 2) << 16; };
    if (file.size() < 0x48 || std::memcmp(file.data(), "ctxb", 4) != 0) return false;
    const uint32_t dataOffset = u32(0x14), w = u16(0x2C), h = u16(0x2E), format = u16(0x30);
    if (format == 0x6752U || format == 0x6754U) return DecodeCtxbUncompressed(file, width, height, rgba);
    const bool alpha = format == 0x675BU;
    if ((format != 0x675BU && format != 0x675AU) || w == 0U || h == 0U || w % 8U || h % 8U || w > 1024U || h > 1024U)
        return false;
    const size_t need = static_cast<size_t>(w) * h / 16U * (alpha ? 16U : 8U);
    if (dataOffset > file.size() || file.size() - dataOffset < need) return false;
    rgba->assign(static_cast<size_t>(w) * h * 4U, 0);
    size_t at = dataOffset;
    for (uint32_t ty = 0; ty < h; ty += 8)
        for (uint32_t tx = 0; tx < w; tx += 8)
            for (const auto [by, bx] : std::array<std::pair<uint32_t, uint32_t>, 4>{{{0, 0}, {0, 4}, {4, 0}, {4, 4}}}) {
                uint64_t alphaWord = ~0ULL;
                if (alpha) {
                    std::memcpy(&alphaWord, &file[at], 8);
                    at += 8;
                }
                uint64_t colourWord = 0;
                std::memcpy(&colourWord, &file[at], 8);
                at += 8;
                uint8_t block[4][4][3];
                DecodeEtc1Block(colourWord, block);
                for (uint32_t x = 0; x < 4; ++x)
                    for (uint32_t y = 0; y < 4; ++y) {
                        uint8_t *texel = &(*rgba)[((ty + by + y) * w + tx + bx + x) * 4U];
                        texel[0] = block[y][x][0], texel[1] = block[y][x][1], texel[2] = block[y][x][2];
                        const uint32_t a = alpha ? static_cast<uint32_t>((alphaWord >> ((x * 4 + y) * 4)) & 15U) : 15U;
                        texel[3] = static_cast<uint8_t>(a * 17U);
                    }
            }
    *width = w, *height = h;
    return true;
}

} // namespace

const VrStoneTexture &VrStoneTextureOf(VrStone stone) { return kTextures[static_cast<size_t>(stone)]; }

const char *VrBossPortrait(int entry) { return entry >= 0 && entry < 9 && gPortraits[entry] ? kPortraitNames[entry] : nullptr; }
bool VrBossPartsLoaded() { return gBossParts; }
bool VrFileSelectPartsLoaded() { return gFileSelectParts; }
const std::vector<uint8_t> *VrVersionCardsAtlas() { return gVersionCards.empty() ? nullptr : &gVersionCards; }

const char *VrDungeonFloorTexture(std::string_view stem, uint32_t *width, uint32_t *height) {
    for (size_t index = 0; index < kDungeonFloorCount; ++index) {
        const std::string_view name = kDungeonFloorFiles[index].Stem;
        if (gDungeonFloorSize[index][0] == 0U || name.size() != stem.size()) continue;
        bool same = true;
        for (size_t at = 0; at < name.size() && same; ++at)
            same = std::tolower(static_cast<unsigned char>(name[at])) == std::tolower(static_cast<unsigned char>(stem[at]));
        if (!same) continue;
        *width = gDungeonFloorSize[index][0], *height = gDungeonFloorSize[index][1];
        return gDungeonFloorNames[index].c_str();
    }
    return nullptr;
}

bool VrStonesReady() { return gStonesReady.load(); }

bool VrStoneBackdrop(uint32_t *width, uint32_t *height) {
    if (gBackdropWidth == 0U) return false;
    *width = gBackdropWidth, *height = gBackdropHeight;
    return true;
}

void BuildVrStoneTextures(const std::filesystem::path &romfs, uint64_t offset, uint64_t size) {
    const auto started = std::chrono::steady_clock::now();
    for (size_t index = 0; index < kTextures.size(); ++index) {
        const auto &texture = kTextures[index];
        const bool slab = texture.Height == texture.Width;
        const auto stone = static_cast<VrStone>(index);
        const auto make = [&](const StoneLook &look) {
            return slab ? MakeStone(look, texture.Width, texture.Height, 28.0F, 14.0F, 26.0F, 4.0F)
                        : MakeStone(look, texture.Width, texture.Height, 26.0F, 18.0F, 34.0F, 5.0F,
                                    stone == VrStone::Gauntlet);
        };
        auto pixels = make(kLooks[index]);
        if (stone == VrStone::Twinrova) {   // Fire on the left into ice on the right
            const auto ice = make(kTwinrovaIce);
            for (uint32_t y = 0; y < texture.Height; ++y)
                for (uint32_t x = 0; x < texture.Width; ++x) {
                    const float t = std::clamp((x / static_cast<float>(texture.Width) - 0.35F) / 0.3F, 0.0F, 1.0F);
                    const size_t at = (static_cast<size_t>(y) * texture.Width + x) * 4U;
                    for (int c = 0; c < 4; ++c)
                        pixels[at + c] = static_cast<uint8_t>(pixels[at + c] * (1.0F - t) + ice[at + c] * t);
                }
        }
        Oot3dNativeGame::Menu::RegisterHostUiTexture(texture.Name, texture.Width, texture.Height, std::move(pixels));
    }
    gStonesReady.store(true);
    // the Boss Challenge's portraits and parts
    for (int entry = 0; entry < 9; ++entry) {
        const auto file = Oot3dNativeGame::ReadOot3dRomFsFile(romfs, offset, size, "misc", kPortraitFiles[entry]);
        std::vector<uint8_t> rgba;
        uint32_t w = 0U, h = 0U;
        if (!file.empty() && DecodeCtxb(file, &w, &h, &rgba) && w == 1024U && h == 256U) {
            Oot3dNativeGame::Menu::RegisterHostUiTexture(kPortraitNames[entry], w, h, std::move(rgba));
            gPortraits[entry] = true;
        }
    }
    {
        const auto file = Oot3dNativeGame::ReadOot3dRomFsFile(romfs, offset, size, "english", "challenge00.ctxb");
        std::vector<uint8_t> rgba;
        uint32_t w = 0U, h = 0U;
        if (!file.empty() && DecodeCtxb(file, &w, &h, &rgba) && w == 512U && h == 256U) {
            Oot3dNativeGame::Menu::RegisterHostUiTexture(kVrBossParts, w, h, std::move(rgba));
            gBossParts = true;
        }
    }
    // the backdrop: the file select's (Europe's English first, then America's)
    for (const char *directory : {"02_EU_ENGLISH", "01_US_ENGLISH", "00_JP_JAPANESE"}) {
        const auto file = Oot3dNativeGame::ReadOot3dRomFsFile(romfs, offset, size, directory, "common_bg01.ctxb");
        std::vector<uint8_t> rgba;
        uint32_t w = 0U, h = 0U;
        if (!file.empty() && DecodeCtxb(file, &w, &h, &rgba)) {
            Oot3dNativeGame::Menu::RegisterHostUiTexture(kVrStoneBackdrop, w, h, std::move(rgba));
            gBackdropWidth = w, gBackdropHeight = h;
            break;
        }
    }
    // the file select's parts
    for (const char *directory : {"02_EU_ENGLISH", "01_US_ENGLISH", "00_JP_JAPANESE"}) {
        const auto file = Oot3dNativeGame::ReadOot3dRomFsFile(romfs, offset, size, directory, "menu_file_select_parts00.ctxb");
        std::vector<uint8_t> rgba;
        uint32_t w = 0U, h = 0U;
        if (!file.empty() && DecodeCtxb(file, &w, &h, &rgba) && w == 512U && h == 256U) {
            Oot3dNativeGame::Menu::RegisterHostUiTexture(kVrFileSelectParts, w, h, std::move(rgba));
            gFileSelectParts = true;
            break;
        }
    }
    // the title's version cards
    {
        const auto file = Oot3dNativeGame::ReadOot3dRomFsFile(romfs, offset, size, "english", "ura.ctxb");
        std::vector<uint8_t> rgba;
        uint32_t w = 0U, h = 0U;
        if (!file.empty() && DecodeCtxb(file, &w, &h, &rgba) && w == 512U && h == 256U) gVersionCards = std::move(rgba);
    }
    // the dungeon maps' floors
    int floors = 0;
    for (size_t index = 0; index < kDungeonFloorCount; ++index) {
        const auto &floor = kDungeonFloorFiles[index];
        const auto file =
            Oot3dNativeGame::ReadOot3dRomFsFile(romfs, offset, size, floor.Folder, std::string(floor.Stem) + ".ctxb");
        std::vector<uint8_t> rgba;
        uint32_t w = 0U, h = 0U;
        if (file.empty() || !DecodeCtxb(file, &w, &h, &rgba)) continue;
        gDungeonFloorNames[index] = std::string("triaevum/host/dmap/") + floor.Stem;
        Oot3dNativeGame::Menu::RegisterHostUiTexture(gDungeonFloorNames[index], w, h, std::move(rgba));
        gDungeonFloorSize[index][0] = w, gDungeonFloorSize[index][1] = h;
        ++floors;
    }
    int portraits = 0;
    for (const bool loaded : gPortraits) portraits += loaded ? 1 : 0;
    std::fprintf(stderr, "TRIAEVUM_VR pause panel: the stone made, the backdrop %ux%u, %d boss portraits, parts %s, "
                 "%d of %zu dungeon floors (%.0f ms)\n", gBackdropWidth, gBackdropHeight, portraits,
                 gBossParts ? "read" : "missing", floors, kDungeonFloorCount,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
}

} // namespace Oot3dA32Window
