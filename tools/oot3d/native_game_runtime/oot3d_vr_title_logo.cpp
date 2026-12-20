#include "oot3d_vr_title_logo.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <string_view>

namespace Oot3dNativeGame {
namespace {

// ---- the lettering: "V" and "R" as our own outlines ------------------------------------------------------------
// Design units: the capitals 1000 high (y down from their top), the pair 1860 wide. A heavy left stroke and a light
// right one, flared serifs (a serif's underside curves into its stem), as the logo's other capitals are drawn.
struct Point {
    float X, Y;
};
using Contour = std::vector<Point>;

// A contour from moves: 'L' a line to (x, y), 'Q' a quadratic through (cx, cy) to (x, y), 'C' a cubic through
// (c1x, c1y), (c2x, c2y) to (x, y); closed back to its start
struct Step {
    char Kind;
    float V[6];
};

Contour Trace(Point start, std::initializer_list<Step> steps, float dx) {
    constexpr int kCurveSteps = 12;
    Contour out{{start.X + dx, start.Y}};
    Point at = start;
    for (const Step &step : steps) {
        if (step.Kind == 'L') {
            at = {step.V[0], step.V[1]};
            out.push_back({at.X + dx, at.Y});
        } else if (step.Kind == 'Q') {
            for (int i = 1; i <= kCurveSteps; ++i) {
                const float t = static_cast<float>(i) / kCurveSteps, s = 1.0F - t;
                out.push_back({s * s * at.X + 2.0F * s * t * step.V[0] + t * t * step.V[2] + dx,
                               s * s * at.Y + 2.0F * s * t * step.V[1] + t * t * step.V[3]});
            }
            at = {step.V[2], step.V[3]};
        } else {
            for (int i = 1; i <= kCurveSteps; ++i) {
                const float t = static_cast<float>(i) / kCurveSteps, s = 1.0F - t;
                const float a = s * s * s, b = 3.0F * s * s * t, c = 3.0F * s * t * t, d = t * t * t;
                out.push_back({a * at.X + b * step.V[0] + c * step.V[2] + d * step.V[4] + dx,
                               a * at.Y + b * step.V[1] + c * step.V[3] + d * step.V[5]});
            }
            at = {step.V[4], step.V[5]};
        }
    }
    return out;
}

constexpr float kPairWidth = 1860.0F, kCapHeight = 1000.0F, kRAt = 930.0F;

const std::vector<Contour> &Lettering() {
    static const std::vector<Contour> contours = [] {
        std::vector<Contour> c;
        // V: serifs over both arms, the heavy arm on the left, a narrow flat foot
        c.push_back(Trace({0, 0}, {{'L', {410, 0}}, {'L', {410, 95}}, {'Q', {335, 100, 318, 150}},
                                   {'L', {505, 700}}, {'L', {690, 150}}, {'Q', {675, 100, 600, 95}},
                                   {'L', {600, 0}}, {'L', {900, 0}}, {'L', {900, 95}}, {'Q', {840, 105, 805, 160}},
                                   {'L', {535, 1000}}, {'L', {425, 1000}}, {'L', {105, 160}},
                                   {'Q', {80, 105, 0, 95}}},
                          0.0F));
        // R: the stem with a flared serif at its top left and a foot both sides, the bowl, the leg out to a foot
        c.push_back(Trace({0, 0}, {{'L', {480, 0}}, {'C', {680, 0, 790, 90, 790, 250}},
                                   {'C', {790, 400, 690, 490, 560, 515}}, {'L', {810, 890}},
                                   {'Q', {845, 915, 930, 920}}, {'L', {930, 1000}}, {'L', {590, 1000}},
                                   {'L', {590, 920}}, {'Q', {635, 915, 620, 890}}, {'L', {430, 550}},
                                   {'L', {300, 550}}, {'L', {300, 860}}, {'Q', {315, 915, 410, 920}},
                                   {'L', {410, 1000}}, {'L', {0, 1000}}, {'L', {0, 920}},
                                   {'Q', {85, 915, 100, 860}}, {'L', {100, 170}}, {'Q', {85, 100, 0, 90}}},
                          kRAt));
        // R's counter
        c.push_back(Trace({300, 100}, {{'L', {470, 100}}, {'C', {560, 100, 600, 165, 600, 255}},
                                       {'C', {600, 355, 550, 450, 450, 450}}, {'L', {300, 450}}},
                          kRAt));
        return c;
    }();
    return contours;
}

// ---- the textures --------------------------------------------------------------------------------------------
struct Pixel {
    uint8_t R, G, B, A;   // 0..15 each
};

struct Target {
    VrTitleLogoTexture Which;
    uint32_t Width, Height;
    uint64_t Hash;                       // FNV-1a 64 of the texture written against
    int OldLeft, OldTop, OldRight, OldBottom;   // The box round the "3D"'s strokes (right, bottom exclusive)
    int Left, Top, Right, Bottom;               // The pixels that may change
    float GlyphLeft, GlyphTop, GlyphWidth, GlyphHeight;   // Where the pair's strokes go (texels)
    bool Red;                            // The title's red, lit from the top left; the strips' black
    float RimSolid, RimFade;             // The white rim: solid to RimSolid texels from the strokes, gone at + RimFade
    float HaloAlpha, HaloReach;          // The strips' faint glow past the rim
    size_t MinimumOldInk;                // Fewer stroke texels than this in the box: not a "3D" there
    float Bold;                          // The strokes thickened by this much each side (texels): the strips' small
                                         // letters as heavy as their neighbours
};

constexpr Target kTargets[] = {
    {VrTitleLogoTexture::Title, 128U, 64U, 0xF01186D15D74FC2AULL, 83, 34, 126, 62, 78, 34, 128, 64,
     85.5F, 39.0F, 37.0F, 20.8F, true, 0.9F, 1.0F, 0.0F, 0.0F, 200U, 0.0F},
    {VrTitleLogoTexture::Strip, 256U, 32U, 0x00683F9454CB2453ULL, 180, 16, 201, 30, 177, 13, 208, 32,
     182.5F, 19.3F, 16.0F, 8.4F, false, 1.3F, 1.0F, 2.0F, 3.2F, 40U, 0.3F},
    {VrTitleLogoTexture::StripMasterQuest, 256U, 32U, 0x58727F56D33A0FB1ULL, 129, 16, 150, 29, 127, 13, 151, 32,
     131.6F, 18.3F, 16.3F, 8.4F, false, 1.3F, 1.0F, 2.0F, 3.2F, 40U, 0.3F},
};

uint64_t Fnv1a64(std::span<const uint8_t> bytes) {
    uint64_t hash = 0xCBF29CE484222325ULL;
    for (const uint8_t byte : bytes) {
        hash ^= byte;
        hash *= 0x100000001B3ULL;
    }
    return hash;
}

// The 3DS's tiling: 8x8 tiles row by row, the texels inside a tile in Z order (x in the even bits); these textures'
// rows run from the top
size_t TexelIndex(uint32_t width, uint32_t x, uint32_t y) {
    const uint32_t tile = (y / 8U) * (width / 8U) + x / 8U;
    uint32_t inner = 0U;
    for (uint32_t bit = 0U; bit < 3U; ++bit)
        inner |= (((x >> bit) & 1U) << (2U * bit)) | (((y >> bit) & 1U) << (2U * bit + 1U));
    return static_cast<size_t>(tile) * 64U + inner;
}

Pixel Get(std::span<const uint8_t> texture, uint32_t width, int x, int y) {
    const size_t at = TexelIndex(width, static_cast<uint32_t>(x), static_cast<uint32_t>(y)) * 2U;
    const uint16_t v = static_cast<uint16_t>(texture[at] | (texture[at + 1U] << 8U));
    return {static_cast<uint8_t>(v >> 12U), static_cast<uint8_t>((v >> 8U) & 15U), static_cast<uint8_t>((v >> 4U) & 15U),
            static_cast<uint8_t>(v & 15U)};
}

void Put(std::span<uint8_t> texture, uint32_t width, int x, int y, Pixel p) {
    const size_t at = TexelIndex(width, static_cast<uint32_t>(x), static_cast<uint32_t>(y)) * 2U;
    const uint16_t v = static_cast<uint16_t>((p.R << 12U) | (p.G << 8U) | (p.B << 4U) | p.A);
    texture[at] = static_cast<uint8_t>(v & 0xFFU);
    texture[at + 1U] = static_cast<uint8_t>(v >> 8U);
}

// A stroke texel: opaque and not the white of a rim (the red or black letters and their edges' blends)
bool Ink(Pixel p) { return p.A >= 14U && std::min({p.R, p.G, p.B}) <= 10U; }
bool White(Pixel p) { return p.A == 0U || std::min({p.R, p.G, p.B}) >= 14U; }

uint8_t Level(float value) { return static_cast<uint8_t>(std::clamp(std::lround(value), 0L, 15L)); }

bool Inside(const std::vector<Contour> &contours, float x, float y) {
    bool inside = false;   // Even-odd: the R's counter is a hole
    for (const Contour &contour : contours)
        for (size_t i = 0, j = contour.size() - 1U; i < contour.size(); j = i++) {
            const Point &a = contour[i], &b = contour[j];
            if ((a.Y > y) != (b.Y > y) && x < (b.X - a.X) * (y - a.Y) / (b.Y - a.Y) + a.X) inside = !inside;
        }
    return inside;
}

float Distance(const std::vector<Contour> &contours, float x, float y) {
    float best = 1e9F;
    for (const Contour &contour : contours)
        for (size_t i = 0, j = contour.size() - 1U; i < contour.size(); j = i++) {
            const Point &a = contour[j], &b = contour[i];
            const float dx = b.X - a.X, dy = b.Y - a.Y, length = dx * dx + dy * dy;
            const float t = length > 0.0F ? std::clamp(((x - a.X) * dx + (y - a.Y) * dy) / length, 0.0F, 1.0F) : 0.0F;
            const float ex = a.X + t * dx - x, ey = a.Y + t * dy - y;
            best = std::min(best, ex * ex + ey * ey);
        }
    return std::sqrt(best);
}

bool Repaint(const Target &target, std::span<uint8_t> texture) {
    const int width = static_cast<int>(target.Width), height = static_cast<int>(target.Height);
    // The "3D"'s strokes (in its box) and the other letters' near it
    std::vector<std::pair<int, int>> old, others;
    const int reach = 6;
    for (int y = std::max(0, target.Top - reach); y < std::min(height, target.Bottom + reach); ++y)
        for (int x = std::max(0, target.Left - reach); x < std::min(width, target.Right + reach); ++x) {
            if (!Ink(Get(texture, target.Width, x, y))) continue;
            const bool inBox = x >= target.OldLeft && x < target.OldRight && y >= target.OldTop && y < target.OldBottom;
            (inBox ? old : others).emplace_back(x, y);
        }
    if (old.size() < target.MinimumOldInk) return false;
    const auto nearest = [](const std::vector<std::pair<int, int>> &set, int x, int y) {
        int best = 1 << 30;
        for (const auto &[sx, sy] : set) best = std::min(best, (sx - x) * (sx - x) + (sy - y) * (sy - y));
        return best;
    };
    // The "3D" taken away: its strokes, rim and glow (the texels nearer its strokes than any other letter's)
    for (int y = target.Top; y < target.Bottom; ++y)
        for (int x = target.Left; x < target.Right; ++x) {
            const int own = nearest(old, x, y);
            if (own <= 5 * 5 && own <= nearest(others, x, y)) Put(texture, target.Width, x, y, {15, 15, 15, 0});
        }
    // The "VR" in its place: texels part-covered blend the letters' colour into the rim's white; the rim (and the
    // strips' glow) is laid under the other letters' texels, never over them
    const auto &contours = Lettering();
    const float sx = target.GlyphWidth / kPairWidth, sy = target.GlyphHeight / kCapHeight;
    const float scale = 0.5F * (sx + sy), bold = target.Bold / scale;   // Texels per design unit; Bold in units
    constexpr int kSamples = 8;
    for (int y = target.Top; y < target.Bottom; ++y)
        for (int x = target.Left; x < target.Right; ++x) {
            // The texel's centre: its distance to the strokes' edge in texels (the design's units scaled per axis;
            // the strokes taken as thickened by Bold); the coverage sampled only where the edge crosses the texel
            const float cx = (x + 0.5F - target.GlyphLeft) / sx, cy = (y + 0.5F - target.GlyphTop) / sy;
            const bool centreIn = Inside(contours, cx, cy);
            const float edge = Distance(contours, cx, cy) * scale + (centreIn ? 0.0F : -target.Bold);
            int covered = 0;
            if (centreIn && edge > 0.75F) {
                covered = kSamples * kSamples;
            } else if (centreIn || edge < 0.75F) {
                for (int j = 0; j < kSamples; ++j)
                    for (int i = 0; i < kSamples; ++i) {
                        const float px = (x + (i + 0.5F) / kSamples - target.GlyphLeft) / sx;
                        const float py = (y + (j + 0.5F) / kSamples - target.GlyphTop) / sy;
                        covered +=
                            Inside(contours, px, py) || (bold > 0.0F && Distance(contours, px, py) < bold) ? 1 : 0;
                    }
            }
            const Pixel was = Get(texture, target.Width, x, y);
            if (covered > 0) {
                const float c = static_cast<float>(covered) / (kSamples * kSamples);
                const float u = std::clamp((x + 0.5F - target.GlyphLeft) / target.GlyphWidth, 0.0F, 1.0F);
                const float v = std::clamp((y + 0.5F - target.GlyphTop) / target.GlyphHeight, 0.0F, 1.0F);
                // The title's red darkens to the bottom right; the strips' letters are near black
                const float r = target.Red ? 14.6F - 3.7F * u - 5.9F * v : 1.1F;
                const float g = target.Red ? 0.0F : 1.1F;
                const float b = target.Red ? std::max(0.0F, 1.5F - 0.84F * u - 0.88F * v) : 1.1F;
                Put(texture, target.Width, x, y,
                    {Level(c * r + (1.0F - c) * 15.0F), Level(c * g + (1.0F - c) * 15.0F),
                     Level(c * b + (1.0F - c) * 15.0F), 15});
                continue;
            }
            float alpha = std::clamp((target.RimSolid + target.RimFade - edge) / target.RimFade, 0.0F, 1.0F);
            if (edge < target.HaloReach) alpha = std::max(alpha, target.HaloAlpha / 15.0F);
            const uint8_t a = Level(alpha * 15.0F);
            if (a > was.A && White(was)) Put(texture, target.Width, x, y, {15, 15, 15, a});
        }
    return true;
}

// ---- the files in the RomFS ----------------------------------------------------------------------------------
uint32_t Get32(std::span<const uint8_t> bytes, size_t at) {
    uint32_t value = 0;
    if (at + 4U <= bytes.size()) std::memcpy(&value, bytes.data() + at, 4U);
    return value;
}
uint16_t Get16(std::span<const uint8_t> bytes, size_t at) {
    uint16_t value = 0;
    if (at + 2U <= bytes.size()) std::memcpy(&value, bytes.data() + at, 2U);
    return value;
}
uint64_t Get64(std::span<const uint8_t> bytes, size_t at) {
    uint64_t value = 0;
    if (at + 8U <= bytes.size()) std::memcpy(&value, bytes.data() + at, 8U);
    return value;
}

constexpr uint32_t kNone = 0xFFFFFFFFU;

struct RomFsFiles {
    const NativeA32RomFsOverlay::BaseReader &Read;
    uint64_t ViewSize = 0U;
    uint64_t FileData = 0U;
    std::vector<uint8_t> Directories, Files;

    bool ReadBytes(uint64_t offset, size_t size, std::vector<uint8_t> &bytes) const {
        bytes.resize(size);
        return offset <= ViewSize && size <= ViewSize - offset && Read(offset, bytes);
    }
    bool Open() {
        std::vector<uint8_t> header;
        if (!ReadBytes(0U, 0x28U, header) || Get32(header, 0) != 0x28U) return false;
        FileData = Get32(header, 0x24);
        return ReadBytes(Get32(header, 0x0C), Get32(header, 0x10), Directories) &&
               ReadBytes(Get32(header, 0x1C), Get32(header, 0x20), Files);
    }
    static bool NameIs(std::span<const uint8_t> table, size_t at, uint32_t length, std::u16string_view name) {
        return length == name.size() * 2U && at + length <= table.size() &&
               std::memcmp(table.data() + at, name.data(), length) == 0;
    }
    // /directories.../file: (its data's view offset, its size)
    std::optional<std::pair<uint64_t, uint64_t>> Find(std::initializer_list<std::u16string_view> path) const {
        uint32_t directory = 0U;
        const auto last = path.end() - 1;
        for (auto part = path.begin(); part != last; ++part) {
            uint32_t found = kNone;
            if (directory + 0x18U > Directories.size()) return std::nullopt;
            for (uint32_t child = Get32(Directories, directory + 0x08U), guard = 0; child != kNone && guard < 65536U;
                 child = Get32(Directories, child + 0x04U), ++guard) {
                if (child + 0x18U > Directories.size()) return std::nullopt;
                if (NameIs(Directories, child + 0x18U, Get32(Directories, child + 0x14U), *part)) {
                    found = child;
                    break;
                }
            }
            if (found == kNone) return std::nullopt;
            directory = found;
        }
        for (uint32_t entry = Get32(Directories, directory + 0x0CU), guard = 0; entry != kNone && guard < 65536U;
             entry = Get32(Files, entry + 0x04U), ++guard) {
            if (entry + 0x20U > Files.size()) break;
            if (NameIs(Files, entry + 0x20U, Get32(Files, entry + 0x1CU), *last))
                return std::pair{FileData + Get64(Files, entry + 0x08U), Get64(Files, entry + 0x10U)};
        }
        return std::nullopt;
    }
};

constexpr uint32_t kRgba4444 = 0x80336752U;   // GL_UNSIGNED_SHORT_4_4_4_4 << 16 | GL_RGBA

// Each texture as repainted once (the same texture is in two models and five languages)
using Repainted = std::vector<std::pair<VrTitleLogoTexture, std::vector<uint8_t>>>;

// One texture inside a file read into memory: repainted, and the changed bytes added as a patch at `fileOffset`
void RepaintIn(const Target &target, std::vector<uint8_t> &file, size_t at, uint64_t fileOffset,
               VrRomFsPatches &patches, VrTitleLogoStats &stats, Repainted &done) {
    const size_t size = static_cast<size_t>(target.Width) * target.Height * 2U;
    if (at > file.size() || size > file.size() - at) {
        ++stats.Missing;
        return;
    }
    std::span<uint8_t> texture(file.data() + at, size);
    const std::vector<uint8_t> before(texture.begin(), texture.end());
    const auto earlier = std::find_if(done.begin(), done.end(), [&](const auto &entry) { return entry.first == target.Which; });
    if (Fnv1a64(texture) != target.Hash) {
        ++stats.Different;
        return;
    }
    if (earlier != done.end()) {
        std::copy(earlier->second.begin(), earlier->second.end(), texture.begin());
    } else if (Repaint(target, texture)) {
        done.emplace_back(target.Which, std::vector<uint8_t>(texture.begin(), texture.end()));
    } else {
        std::copy(before.begin(), before.end(), texture.begin());
        ++stats.Different;
        return;
    }
    size_t first = 0, last = size;
    while (first < size && texture[first] == before[first]) ++first;
    while (last > first && texture[last - 1U] == before[last - 1U]) --last;
    if (first < last)
        patches.emplace_back(fileOffset + at + first, std::vector<uint8_t>(texture.begin() + static_cast<ptrdiff_t>(first),
                                                                           texture.begin() + static_cast<ptrdiff_t>(last)));
    ++stats.Repainted;
}

const Target &TargetOf(VrTitleLogoTexture which) {
    for (const Target &target : kTargets)
        if (target.Which == which) return target;
    return kTargets[0];
}

// zelda_mag.zar's models (ZAR: the files' sizes and names at +0x10, their offsets at +0x14) -> each title_logo
// model's "title_all" (CMB: the texture chunk's offset at +0x2C, the texture data's at +0x40; 36-byte entries)
void RepaintTitleModels(std::vector<uint8_t> &zar, uint64_t zarOffset, VrRomFsPatches &patches,
                        VrTitleLogoStats &stats, Repainted &done) {
    const Target &target = TargetOf(VrTitleLogoTexture::Title);
    if (zar.size() < 0x20U || std::memcmp(zar.data(), "ZAR\x01", 4U) != 0) {
        stats.Missing += 2U;
        return;
    }
    const uint32_t count = Get16(zar, 0x0A), meta = Get32(zar, 0x10), offsets = Get32(zar, 0x14);
    for (const std::string_view model : {"Model/title_logo_jpeu.cmb", "Model/title_logo_us.cmb"}) {
        size_t cmb = 0U;
        for (uint32_t index = 0; index < count && cmb == 0U; ++index) {
            const uint32_t name = Get32(zar, meta + index * 8U + 4U);
            if (name < zar.size() && zar.size() - name > model.size() &&
                std::memcmp(zar.data() + name, model.data(), model.size()) == 0 && zar[name + model.size()] == 0U)
                cmb = Get32(zar, offsets + index * 4U);
        }
        if (cmb == 0U || cmb + 0x44U > zar.size() || std::memcmp(zar.data() + cmb, "cmb ", 4U) != 0) {
            ++stats.Missing;
            continue;
        }
        const size_t chunk = cmb + Get32(zar, cmb + 0x2CU), data = cmb + Get32(zar, cmb + 0x40U);
        bool found = false;
        if (chunk + 12U <= zar.size() && std::memcmp(zar.data() + chunk, "tex ", 4U) == 0)
            for (uint32_t index = 0, textures = Get32(zar, chunk + 8U); index < textures && index < 64U; ++index) {
                const size_t entry = chunk + 12U + index * 36U;
                if (entry + 36U > zar.size()) break;
                if (std::memcmp(zar.data() + entry + 20U, "title_all\0", 10U) != 0) continue;
                if (Get16(zar, entry + 8U) != target.Width || Get16(zar, entry + 10U) != target.Height ||
                    Get32(zar, entry + 12U) != kRgba4444)
                    break;
                RepaintIn(target, zar, data + Get32(zar, entry + 16U), zarOffset, patches, stats, done);
                found = true;
                break;
            }
        if (!found) ++stats.Missing;
    }
}

// A CTXB holding one texture (its chunk at the offset at +0x10, the data at the offset at +0x14)
void RepaintCtxb(const Target &target, std::vector<uint8_t> &ctxb, uint64_t ctxbOffset, VrRomFsPatches &patches,
                 VrTitleLogoStats &stats, Repainted &done) {
    const size_t chunk = Get32(ctxb, 0x10);
    if (ctxb.size() < 0x48U || std::memcmp(ctxb.data(), "ctxb", 4U) != 0 || chunk + 0x30U > ctxb.size() ||
        std::memcmp(ctxb.data() + chunk, "tex ", 4U) != 0 || Get16(ctxb, chunk + 0x14U) != target.Width ||
        Get16(ctxb, chunk + 0x16U) != target.Height || Get32(ctxb, chunk + 0x18U) != kRgba4444) {
        ++stats.Missing;
        return;
    }
    RepaintIn(target, ctxb, Get32(ctxb, 0x14) + Get32(ctxb, chunk + 0x1CU), ctxbOffset, patches, stats, done);
}

} // namespace

bool RepaintVrTitleLogo(VrTitleLogoTexture which, std::span<uint8_t> texture) {
    const Target &target = TargetOf(which);
    if (texture.size() != static_cast<size_t>(target.Width) * target.Height * 2U || Fnv1a64(texture) != target.Hash)
        return false;
    const std::vector<uint8_t> before(texture.begin(), texture.end());
    if (Repaint(target, texture)) return true;
    std::copy(before.begin(), before.end(), texture.begin());
    return false;
}

void CollectVrTitleLogoPatches(const NativeA32RomFsOverlay::BaseReader &read, uint64_t viewSize,
                               VrRomFsPatches &patches, VrTitleLogoStats *stats) {
    VrTitleLogoStats local;
    VrTitleLogoStats &count = stats != nullptr ? *stats : local;
    RomFsFiles romfs{read, viewSize, 0U, {}, {}};
    if (!romfs.Open()) {
        count.Missing += 12U;
        return;
    }
    std::vector<uint8_t> bytes;
    Repainted done;
    if (const auto zar = romfs.Find({u"actor", u"zelda_mag.zar"});
        zar && zar->second <= 4U * 1024U * 1024U && romfs.ReadBytes(zar->first, static_cast<size_t>(zar->second), bytes))
        RepaintTitleModels(bytes, zar->first, patches, count, done);
    else
        count.Missing += 2U;
    for (const std::u16string_view language : {u"english", u"french", u"german", u"italian", u"spanish"})
        for (const auto &[name, which] : {std::pair{u"menu_title_logo.ctxb", VrTitleLogoTexture::Strip},
                                          std::pair{u"menu_title_logo_ura.ctxb", VrTitleLogoTexture::StripMasterQuest}}) {
            const auto file = romfs.Find({u"misc", u"eu", language, name});
            if (!file || file->second > 1024U * 1024U || !romfs.ReadBytes(file->first, static_cast<size_t>(file->second), bytes)) {
                ++count.Missing;
                continue;
            }
            RepaintCtxb(TargetOf(which), bytes, file->first, patches, count, done);
        }
}

} // namespace Oot3dNativeGame
