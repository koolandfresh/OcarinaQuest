#include "oot3d_vr_town.h"

#include "fast/vr/vr_head.h"
#include "fast/vr/vr_market_clusters.h"
#include "oot3d_native_a32_process.h"
#include "oot3d_vr_camera.h"
#include "oot3d_vr_combat.h"
#include "oot3d_vr_randomizer_travel.h"
#include "fast/extension/pica_texture_decode.h"
#include "oot3d/renderer/azahar_texture_pack.h"
#include "oot3d_vr_solid_models.h"
#include "oot3d_vr_court_wall.h"
#include "oot3d_vr_zone_vis.h"

#include <stb_image.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <limits>
#include <chrono>
#include <map>
#include <optional>
#include <sstream>
#include <system_error>
#include <memory>
#include <atomic>
#include <mutex>
#include <thread>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Oot3dA32Window {
namespace {

// The Quest has the Market's blue stall, its crowd and two pairs of townspeople out of the square, to save draws there,
// and a bench in the stall's place. The PC has them all where the game puts them, and its town files to match.
#if defined(__ANDROID__)
constexpr bool kMarketMoves = true;
#else
constexpr bool kMarketMoves = false;
#endif

using Oot3dNativeGame::Oot3dPicaVertexFormat;
using Oot3dNativeGame::Oot3dPicaVulkanDrawPlan;

size_t FormatSize(Oot3dPicaVertexFormat format) {
    switch (format) {
    case Oot3dPicaVertexFormat::SignedByte:
    case Oot3dPicaVertexFormat::UnsignedByte: return 1U;
    case Oot3dPicaVertexFormat::SignedShort: return 2U;
    case Oot3dPicaVertexFormat::Float: return 4U;
    }
    return 4U;
}

// One component of an attribute in a binding's bytes (NaN past their end)
float Component(std::span<const uint8_t> bytes, size_t offset, Oot3dPicaVertexFormat format, unsigned index) {
    const size_t size = FormatSize(format);
    const size_t at = offset + size * index;
    if (at + size > bytes.size()) return std::numeric_limits<float>::quiet_NaN();
    switch (format) {
    case Oot3dPicaVertexFormat::SignedByte: return static_cast<float>(static_cast<int8_t>(bytes[at]));
    case Oot3dPicaVertexFormat::UnsignedByte: return static_cast<float>(bytes[at]);
    case Oot3dPicaVertexFormat::SignedShort: {
        int16_t value = 0;
        std::memcpy(&value, bytes.data() + at, sizeof(value));
        return static_cast<float>(value);
    }
    case Oot3dPicaVertexFormat::Float: {
        float value = 0.0F;
        std::memcpy(&value, bytes.data() + at, sizeof(value));
        return value;
    }
    }
    return 0.0F;
}

const char *FormatName(Oot3dPicaVertexFormat format) {
    switch (format) {
    case Oot3dPicaVertexFormat::SignedByte: return "s8";
    case Oot3dPicaVertexFormat::UnsignedByte: return "u8";
    case Oot3dPicaVertexFormat::SignedShort: return "s16";
    case Oot3dPicaVertexFormat::Float: return "f32";
    }
    return "?";
}

// TRIAEVUM_VR_MESH_TRACE=<folder>: the play scene's meshes, each once
void TraceMesh(const Oot3dPicaVulkanDrawPlan &plan, int scene, const char *folder) {
    if (plan.CompositionDomain != Oot3dNativeGame::Oot3dPicaCompositionDomain::Scene) return;
    static std::set<std::tuple<int, uint32_t, uint32_t, uint64_t, uint32_t>> seen;
    static unsigned shaders = 0U;
    static std::ofstream out = [folder] {
        std::filesystem::create_directories(folder);
        return std::ofstream(std::filesystem::path(folder) / "meshes.txt");
    }();
    const uint64_t texture = plan.Textures.empty() ? 0U : plan.Textures.front().NativeContentHash;
    const auto key = std::make_tuple(scene, plan.Composition.SourcePc, plan.VertexCount, texture,
                                     plan.Textures.empty() ? 0U : plan.Textures.front().State.PhysicalAddress);
    if (seen.size() >= 600U || !seen.insert(key).second || !out) return;
    const unsigned number = static_cast<unsigned>(seen.size());
    char line[512];
    const auto put = [&](const char *format, auto... values) {
        std::snprintf(line, sizeof(line), format, values...);
        out << line << '\n';
    };
    put("== mesh %u: scene %d, pc 0x%08X value 0x%08X layer %u provenance %u actor %d (0x%llX), %s%s, topology %u, "
        "%u vertices, %zu index bytes, base vertex %d, submission %llu",
        number, scene, plan.Composition.SourcePc, plan.Composition.NativeValue,
        static_cast<unsigned>(plan.Composition.Layer), static_cast<unsigned>(plan.Composition.Provenance),
        plan.Composition.NativeActorGeometry ? 1 : 0,
        static_cast<unsigned long long>(plan.Composition.NativeActorIdentity), plan.Indexed ? "indexed" : "arrays",
        plan.Indexed ? (plan.IndicesAre16Bit ? " u16" : " u8") : "", static_cast<unsigned>(plan.State.Topology),
        plan.VertexCount, plan.ResolvedIndexBytes().size(), plan.BaseVertex,
        static_cast<unsigned long long>(plan.SubmissionId));
    for (const auto &t : plan.Textures)
        put("  texture %u: 0x%08X %ux%u format %u enabled %d hash 0x%016llX", static_cast<unsigned>(t.Slot),
            t.State.PhysicalAddress, static_cast<unsigned>(t.State.Width), static_cast<unsigned>(t.State.Height),
            static_cast<unsigned>(t.State.Format), t.State.Enabled ? 1 : 0,
            static_cast<unsigned long long>(t.NativeContentHash));
    for (const auto &b : plan.VertexBindings)
        put("  binding %u: stride %u, %zu bytes, %s, from 0x%08X", static_cast<unsigned>(b.Binding),
            static_cast<unsigned>(b.ByteStride), b.ResolvedBytes().size(),
            b.InputRate == Oot3dNativeGame::Oot3dPicaVertexInputRate::PerVertex ? "per vertex" : "per instance",
            b.SourcePhysicalAddress);
    const auto *program = plan.VertexShader.TemporalProgram.get();
    if (program != nullptr) {
        const auto &transform = program->Hooks.Transform;
        put("  transform: operation %u, projection c%u x%u, view c%u x%u, model c%u x%u, position v%u, normal v%u",
            static_cast<unsigned>(transform.Operation), transform.ProjectionFirstUniform,
            transform.ProjectionRowCount, transform.ViewFirstUniform, transform.ViewRowCount,
            transform.ModelFirstUniform, transform.ModelRowCount, transform.PositionInputRegister,
            transform.NormalInputRegister);
    }
    // Each attribute: its layout, its decoded range over the binding's vertices, the first three
    for (const auto &a : plan.VertexAttributes) {
        const auto binding = std::find_if(plan.VertexBindings.begin(), plan.VertexBindings.end(),
                                          [&](const auto &b) { return b.Binding == a.Binding; });
        if (binding == plan.VertexBindings.end() || binding->ByteStride == 0U) {
            put("  attribute v%u: binding %u (none) %s x%u +%u", a.Location, a.Binding, FormatName(a.Format),
                a.ComponentCount, a.ByteOffset);
            continue;
        }
        const auto bytes = binding->ResolvedBytes();
        const size_t count = bytes.size() / binding->ByteStride;
        std::array<float, 4> low{}, high{};
        low.fill(std::numeric_limits<float>::infinity());
        high.fill(-std::numeric_limits<float>::infinity());
        for (size_t v = 0; v < count; ++v)
            for (unsigned c = 0; c < a.ComponentCount && c < 4U; ++c) {
                const float value = Component(bytes, v * binding->ByteStride + a.ByteOffset, a.Format, c);
                low[c] = std::min(low[c], value), high[c] = std::max(high[c], value);
            }
        put("  attribute v%u: binding %u %s x%u +%u, %zu vertices: x %.1f..%.1f y %.1f..%.1f z %.1f..%.1f w %.1f..%.1f",
            a.Location, a.Binding, FormatName(a.Format), a.ComponentCount, a.ByteOffset, count, low[0], high[0],
            low[1], high[1], low[2], high[2], low[3], high[3]);
        for (size_t v = 0; v < std::min<size_t>(count, 3U); ++v) {
            float c[4] = {};
            for (unsigned i = 0; i < a.ComponentCount && i < 4U; ++i)
                c[i] = Component(bytes, v * binding->ByteStride + a.ByteOffset, a.Format, i);
            put("    [%zu] %.3f %.3f %.3f %.3f", v, c[0], c[1], c[2], c[3]);
        }
    }
    // The game's float uniforms in use
    const auto &floats = plan.VertexShader.Uniforms.Floats;
    for (size_t i = 0; i < floats.size(); ++i) {
        const auto &f = floats[i];
        if (f[0] == 0.0F && f[1] == 0.0F && f[2] == 0.0F && f[3] == 0.0F) continue;
        put("  c%zu: %.5f %.5f %.5f %.5f", i, f[0], f[1], f[2], f[3]);
    }
    float eye[3], at[3], up[3];
    if (VrSubmittedView(eye, at, up))
        put("  view: eye %.1f %.1f %.1f at %.1f %.1f %.1f up %.2f %.2f %.2f", eye[0], eye[1], eye[2], at[0], at[1],
            at[2], up[0], up[1], up[2]);
    // A world-space mesh (the room's: positions f32 x3 at v0, texture coordinates at v3): its triangles
    // as mesh<n>.obj (v x y z, vt raw s t, f)
    if (!plan.Composition.NativeActorGeometry && plan.Indexed && plan.IndicesAre16Bit) {
        const auto attribute = [&](uint8_t location) -> const Oot3dNativeGame::Oot3dPicaVulkanVertexAttribute * {
            for (const auto &a : plan.VertexAttributes)
                if (a.Location == location) return &a;
            return nullptr;
        };
        const auto binding = [&](uint8_t index) -> const Oot3dNativeGame::Oot3dPicaVulkanVertexBinding * {
            for (const auto &b : plan.VertexBindings)
                if (b.Binding == index) return &b;
            return nullptr;
        };
        const auto *position = attribute(0), *texcoord = attribute(3);
        const auto *positions = position != nullptr ? binding(position->Binding) : nullptr;
        const auto *texcoords = texcoord != nullptr ? binding(texcoord->Binding) : nullptr;
        if (position != nullptr && position->Format == Oot3dPicaVertexFormat::Float && position->ComponentCount >= 3U &&
            positions != nullptr && positions->ByteStride != 0U) {
            std::ofstream obj(std::filesystem::path(folder) / ("mesh" + std::to_string(number) + ".obj"));
            const auto bytes = positions->ResolvedBytes();
            const size_t count = bytes.size() / positions->ByteStride;
            for (size_t v = 0; v < count; ++v) {
                const size_t at = v * positions->ByteStride + position->ByteOffset;
                obj << "v " << Component(bytes, at, position->Format, 0) << ' ' << Component(bytes, at, position->Format, 1)
                    << ' ' << Component(bytes, at, position->Format, 2) << '\n';
                if (texcoord != nullptr && texcoords != nullptr && texcoords->ByteStride != 0U) {
                    const auto uv = texcoords->ResolvedBytes();
                    const size_t uvAt = v * texcoords->ByteStride + texcoord->ByteOffset;
                    obj << "vt " << Component(uv, uvAt, texcoord->Format, 0) << ' '
                        << Component(uv, uvAt, texcoord->Format, 1) << '\n';
                }
            }
            const auto indices = plan.ResolvedIndexBytes();
            for (size_t i = 0; i + 6U <= indices.size() && i / 2U + 3U <= plan.VertexCount; i += 6U) {
                uint16_t t[3];
                std::memcpy(t, indices.data() + i, sizeof(t));
                obj << 'f';
                for (uint16_t index : t) obj << ' ' << (static_cast<int>(index) + plan.BaseVertex + 1);
                obj << '\n';
            }
            put("  (triangles written: mesh%u.obj)", number);
        }
    }
    // Its vertex shader, once per program
    static std::set<uint64_t> written;
    if (shaders < 40U && written.insert(plan.VertexShader.StateKey).second) {
        ++shaders;
        std::ofstream(std::filesystem::path(folder) / ("vs_mesh" + std::to_string(number) + ".glsl"))
            << plan.ResolvedVertexShaderSource();
        put("  (vertex shader written: vs_mesh%u.glsl)", number);
    }
    out.flush();
}

// ---- The added walls ------------------------------------------------------------------------
// A room mesh's vertex, as the town's CMB draws lay it out: position f32 x3 (world units), normal
// s8 x3, colour u8 x4 (its baked shade), texture coordinate s16 x2 (the draw's own mapping)
struct TownVertex {
    float Position[3];
    int8_t Normal[3];
    uint8_t Colour[4];
    int16_t Uv[2];
};

using Vec = std::array<float, 3>;

// A wall's frame: a point at its foot where it starts, its horizontal direction along it and the
// way it faces, so that along x up = outward (a frame of the same hand as every other)
struct WallFrame {
    Vec Origin, Along, Outward;
};

// What is added to one draw of a scene (the scene's draw: its first texture's content hash, its
// index count as the game draws it): new triangles (a list), and copies of its own triangles from a
// box of one wall moved onto another
struct TownCopy {
    std::array<float, 6> Box;       // x0 x1 y0 y1 z0 z1: the source triangles wholly inside
    std::array<float, 6> Exclude;   // ... less those whose centre is inside this (x0 > x1: none)
    WallFrame Source, Target;
    float ScaleAlong = 1.0F, ScaleUp = 1.0F;
    std::vector<TownVertex> Extra;  // triangles in the source wall's space, moved with the copy
    bool BothSides = false;         // each triangle also drawn from behind (props built for one view)
    bool Twin = false;              // ... or its twin added, turned half round about its middle (a
                                    // prop built on its camera side only: its other side)
    std::array<float, 6> Exclude2 = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F};   // A second box left out
    float TwinX = std::numeric_limits<float>::quiet_NaN(), TwinZ = 0.0F;   // The twin's axis (NaN: the middle)
    bool TwinOnly = false;          // the twin alone (the triangles stay where they are: no copy of them)
    bool SkipOriginal = false;      // no copy of the triangles themselves (their back sides alone: BothSides)
};
struct TownPiece {
    int Scene;
    uint64_t TextureHash;
    uint32_t VertexCount;
    std::vector<TownVertex> Triangles;
    std::vector<TownCopy> Copies;
    std::vector<std::array<float, 6>> Hide;   // boxes: the draw's own triangles wholly inside left out
    // What is made here (its shades given as if the wall were 130) takes the shade of the draw's own
    // vertices inside this box: the same wall by day, at night and ruined, each as its own bricks are
    bool ShadeMatch = false;
    std::array<float, 6> ShadeFrom{};
};

int16_t ClampUv(float value) { return static_cast<int16_t>(std::clamp(value, -32768.0F, 32767.0F)); }

float Dot(const Vec &a, const Vec &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// A point (or, `direction`, a normal) of the source wall's space in the target's
Vec MoveToWall(const Vec &p, const TownCopy &copy, bool direction) {
    const auto &s = copy.Source, &t = copy.Target;
    Vec local = p;
    if (!direction)
        for (int i = 0; i < 3; ++i) local[i] -= s.Origin[i];
    const float along = Dot(local, s.Along) * (direction ? 1.0F : copy.ScaleAlong);
    const float up = local[1] * (direction ? 1.0F : copy.ScaleUp);
    const float out = Dot(local, s.Outward);
    Vec result{};
    for (int i = 0; i < 3; ++i)
        result[i] = (direction ? 0.0F : t.Origin[i]) + t.Along[i] * along + (i == 1 ? up : 0.0F) + t.Outward[i] * out;
    return result;
}

// A wall's texture mapping, as the scene's own: s along the wall from its start, t up from the
// ground (texture units per world unit, and their values at the start and the ground)
struct WallMapping {
    float SPerUnit, SStart, TPerUnit, TGround;
};

// A convex polygon cut to y >= `limit` (`above`) or y <= `limit`, its order kept
std::vector<Vec> ClipY(const std::vector<Vec> &in, float limit, bool above) {
    std::vector<Vec> out;
    for (size_t i = 0; i < in.size(); ++i) {
        const Vec &a = in[i], &b = in[(i + 1) % in.size()];
        const bool aIn = above ? a[1] >= limit : a[1] <= limit;
        const bool bIn = above ? b[1] >= limit : b[1] <= limit;
        if (aIn) out.push_back(a);
        if (aIn != bIn) {
            const float f = (limit - a[1]) / (b[1] - a[1]);
            out.push_back({a[0] + (b[0] - a[0]) * f, limit, a[2] + (b[2] - a[2]) * f});
        }
    }
    return out;
}

// A flat polygon of a wall (a fan from its first corner), corners in order so that the face looks
// along `outward` (the side it is seen from); `along` is the wall's horizontal direction from
// `origin` for the texture's s
void AddWallPolygon(std::vector<TownVertex> &out, const std::vector<Vec> &points, const Vec &outward,
                    const Vec &origin, const Vec &along, const WallMapping &map, uint8_t shade) {
    const auto vertex = [&](const Vec &p) {
        TownVertex v{};
        for (int i = 0; i < 3; ++i) {
            v.Position[i] = p[i];
            v.Normal[i] = static_cast<int8_t>(std::lround(outward[i] * 127.0F));
        }
        const float distance = (p[0] - origin[0]) * along[0] + (p[2] - origin[2]) * along[2];
        v.Uv[0] = ClampUv(map.SStart + map.SPerUnit * distance);
        v.Uv[1] = ClampUv(map.TGround + map.TPerUnit * p[1]);
        v.Colour[0] = v.Colour[1] = v.Colour[2] = shade, v.Colour[3] = 255U;
        return v;
    };
    for (size_t i = 1; i + 1 < points.size(); ++i) {
        out.push_back(vertex(points[0]));
        out.push_back(vertex(points[i]));
        out.push_back(vertex(points[i + 1]));
    }
}

// One of the Market Entrance's versions (child by day, by night, ruined): the same two houses
// half-built (the half-timbered one's west gable alone, a lone roof west of the street), each
// version its own draws
struct FacadeSource {
    uint64_t Hash;
    uint32_t Count;
    bool Door;     // the plank door added with it (the timber)
    bool Window;   // its middle ground-floor window left out (where the door goes)
};
struct EntranceVersion {
    int Scene;
    uint64_t Plaster;               // the plaster below `Split` (to the eaves): its draw and mapping
    uint32_t PlasterCount;
    WallMapping PlasterMap;
    float Split;                    // The gables above it are in the upper plaster's draw (none: high)
    uint64_t PlasterUpper;
    uint32_t PlasterUpperCount;
    WallMapping PlasterUpperMap;
    uint64_t Tiles;                 // the red tiles: the lone roof's draw, its ends in x
    uint32_t TilesCount;
    float RoofWest, RoofEast;
    uint8_t Shade;                  // the new plaster's and tiles' baked shade
    std::vector<FacadeSource> Facade;
};

void AddEntranceHouses(std::vector<TownPiece> &list, const EntranceVersion &version) {
    const Vec east{1, 0, 0}, west{-1, 0, 0}, south{0, 0, 1}, north{0, 0, -1};
    TownPiece lower{version.Scene, version.Plaster, version.PlasterCount, {}, {}};
    TownPiece upper{version.Scene, version.PlasterUpper, version.PlasterUpperCount, {}, {}};
    // A plaster polygon: below the split in the lower draw, above it in the upper one. Its foot is 30
    // below the ground: the street's floor stops a little short of some of these walls, and the gap
    // between would show the sky beneath the town.
    const auto plaster = [&](std::initializer_list<Vec> corners, const Vec &outward, const Vec &origin,
                             const Vec &along) {
        std::vector<Vec> polygon(corners);
        for (auto &corner : polygon)
            if (corner[1] <= 0.0F) corner[1] = -30.0F;
        const auto below = ClipY(polygon, version.Split, false);
        if (below.size() >= 3U)
            AddWallPolygon(lower.Triangles, below, outward, origin, along, version.PlasterMap, version.Shade);
        const auto above = ClipY(polygon, version.Split, true);
        if (above.size() >= 3U && version.PlasterUpper != 0U)
            AddWallPolygon(upper.Triangles, above, outward, origin, along, version.PlasterUpperMap, version.Shade);
    };
    // The half-timbered house (x 86..528, z 1873.7..2240.7; its roof's ridge y 560.1 at z 2045.4,
    // its eaves 288.8 at z 2252.5 and 291.2 at 1857.1): only its west gable was built. Its south
    // wall, along the street (up to the roof, 304.3), the north one (314.9) and the east gable.
    plaster({{86.0F, 0.0F, 2240.7F}, {528.0F, 0.0F, 2240.7F}, {528.0F, 304.3F, 2240.7F}, {86.0F, 304.3F, 2240.7F}},
            south, {86.0F, 0.0F, 2240.7F}, east);
    plaster({{528.0F, 0.0F, 1873.7F}, {86.0F, 0.0F, 1873.7F}, {86.0F, 314.9F, 1873.7F}, {528.0F, 314.9F, 1873.7F}},
            north, {528.0F, 0.0F, 1873.7F}, west);
    plaster({{528.0F, 0.0F, 2240.7F}, {528.0F, 0.0F, 1873.7F}, {528.0F, 314.9F, 1873.7F}, {528.0F, 560.1F, 2045.4F},
             {528.0F, 304.3F, 2240.7F}},
            east, {528.0F, 0.0F, 2240.7F}, north);
    // The lone roof west of the street (its eaves y 226 at z 2170, its ridge 520 at 2000): one slope
    // and nothing else. A house under it: walls 8.7 in from its ends and 11.8 in from its eaves as
    // the half-timbered one's (z 1841.8..2158.2, up to 246.4), its gables to the ridge, and the
    // roof's other slope.
    const float w = version.RoofWest + 8.7F, e = version.RoofEast - 8.7F;
    plaster({{w, 0.0F, 2158.2F}, {e, 0.0F, 2158.2F}, {e, 246.4F, 2158.2F}, {w, 246.4F, 2158.2F}}, south,
            {w, 0.0F, 2158.2F}, east);
    plaster({{e, 0.0F, 1841.8F}, {w, 0.0F, 1841.8F}, {w, 246.4F, 1841.8F}, {e, 246.4F, 1841.8F}}, north,
            {e, 0.0F, 1841.8F}, west);
    plaster({{e, 0.0F, 2158.2F}, {e, 0.0F, 1841.8F}, {e, 246.4F, 1841.8F}, {e, 520.0F, 2000.0F}, {e, 246.4F, 2158.2F}},
            east, {e, 0.0F, 2158.2F}, north);
    plaster({{w, 0.0F, 1841.8F}, {w, 0.0F, 2158.2F}, {w, 246.4F, 2158.2F}, {w, 520.0F, 2000.0F}, {w, 246.4F, 1841.8F}},
            west, {w, 0.0F, 1841.8F}, south);
    list.push_back(std::move(lower));
    if (!upper.Triangles.empty()) list.push_back(std::move(upper));
    // That roof's north slope, the south one mirrored about the ridge (its tiles as the south
    // slope's: s 0 at its east end to 32767 at its west, t 0 at the eaves to 32426 at the ridge)
    {
        TownPiece roof{version.Scene, version.Tiles, version.TilesCount, {}, {}};
        const float roofWest = version.RoofWest, roofEast = version.RoofEast;
        const auto tile = [&](float x, float y, float z, int16_t t) {
            TownVertex v{};
            v.Position[0] = x, v.Position[1] = y, v.Position[2] = z;
            v.Normal[0] = 0, v.Normal[1] = 64, v.Normal[2] = -110;
            v.Colour[0] = v.Colour[1] = v.Colour[2] = version.Shade, v.Colour[3] = 255U;
            v.Uv[0] = ClampUv((roofEast - x) / (roofEast - roofWest) * 32767.0F);
            v.Uv[1] = t;
            return v;
        };
        const TownVertex a = tile(roofEast, 226.0F, 1830.0F, 0), b = tile(roofWest, 226.0F, 1830.0F, 0),
                         c = tile(roofWest, 520.0F, 2000.0F, 32426), d = tile(roofEast, 520.0F, 2000.0F, 32426);
        roof.Triangles = {a, b, c, a, c, d};
        list.push_back(std::move(roof));
    }
    // The new walls' fronts, with windows and doors: the half-timbered house's west gable (x 86,
    // z 1873.7..2240.7 from its plaster's end to end: two windows below, a beam, two windows between
    // braces, a beam, two in the gable) copied onto each new wall seen from the street - its beams,
    // window frames and shutters, their shadows (and the child's flower boxes and ivy), each from its
    // own draw - fitted to the wall's width and height. On each, its middle ground-floor window (z
    // 2010..2085) is a plank door instead, of its beams' timber.
    const WallFrame gable{{86.0F, 0.0F, 1873.7F}, {0, 0, 1}, {-1, 0, 0}};
    struct Front {
        WallFrame Target;
        float ScaleAlong, ScaleUp, Top;   // Top: the source's height copied
    };
    const float width = e - w;
    const Front fronts[] = {
        // the new house's street gable (its eaves 246.4: the whole gable, lower)
        {{{e, 0.0F, 2158.2F}, {0, 0, -1}, {1, 0, 0}}, 316.4F / 367.0F, 246.4F / 304.3F, 600.0F},
        // its south wall, to the gate, and its north one: the two floors below the gable
        {{{w, 0.0F, 2158.2F}, {1, 0, 0}, {0, 0, 1}}, width / 367.0F, 246.4F / 304.3F, 300.0F},
        {{{e, 0.0F, 1841.8F}, {-1, 0, 0}, {0, 0, -1}}, width / 367.0F, 246.4F / 304.3F, 300.0F},
        // the half-timbered house's south wall, along the street (442 wide), and its north one
        {{{86.0F, 0.0F, 2240.7F}, {1, 0, 0}, {0, 0, 1}}, 442.0F / 367.0F, 1.0F, 300.0F},
        {{{528.0F, 0.0F, 1873.7F}, {-1, 0, 0}, {0, 0, -1}}, 442.0F / 367.0F, 1.0F, 300.0F},
    };
    // The plank door: four planks of the beams' timber (a post's mapping: s 250..7754 across, t 63
    // up to 8000 over its 100 units), 2 units out from the plaster
    std::vector<TownVertex> door;
    {
        constexpr float kLeft = 2018.0F, kRight = 2076.0F, kHeight = 100.0F, kOut = 84.0F;
        constexpr int kPlanks = 4;
        for (int p = 0; p < kPlanks; ++p) {
            const float z0 = kLeft + (kRight - kLeft) * static_cast<float>(p) / kPlanks;
            const float z1 = kLeft + (kRight - kLeft) * static_cast<float>(p + 1) / kPlanks;
            const auto corner = [&](float z, float y, int16_t s, int16_t t) {
                TownVertex v{};
                v.Position[0] = kOut, v.Position[1] = y, v.Position[2] = z;
                v.Normal[0] = -127, v.Normal[1] = 0, v.Normal[2] = 0;
                v.Colour[0] = v.Colour[1] = v.Colour[2] = 140U, v.Colour[3] = 255U;
                v.Uv[0] = s, v.Uv[1] = t;
                return v;
            };
            // Seen from -x, along +z: a fan whose normal is -x
            const TownVertex a = corner(z0, 0.0F, 250, 63), b = corner(z1, 0.0F, 7754, 63),
                             c = corner(z1, kHeight, 7754, 8000), d = corner(z0, kHeight, 250, 8000);
            door.insert(door.end(), {a, b, c, a, c, d});
        }
    }
    for (const auto &source : version.Facade) {
        TownPiece piece{version.Scene, source.Hash, source.Count, {}, {}};
        for (const auto &front : fronts) {
            TownCopy copy;
            copy.Box = {60.0F, 102.0F, -110.0F, front.Top, 1860.0F, 2245.0F};
            copy.Exclude = source.Window ? std::array<float, 6>{55.0F, 102.0F, 20.0F, 112.0F, 2010.0F, 2085.0F}
                                         : std::array<float, 6>{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F};
            copy.Source = gable;
            copy.Target = front.Target;
            copy.ScaleAlong = front.ScaleAlong, copy.ScaleUp = front.ScaleUp;
            if (source.Door) copy.Extra = door;
            piece.Copies.push_back(std::move(copy));
        }
        list.push_back(std::move(piece));
    }
}

// A roof slope of tiles from its eave line (y, z) up to its ridge line, between x0 and x1 (x0 < x1),
// in panels of at most `panel` units each way, each mapped from 0 (s across, t up the slope) so the
// tiles repeat as the scene's own; its face looks up and out from the ridge
void AddRoofSlope(std::vector<TownVertex> &out, float x0, float x1, float eaveY, float eaveZ, float ridgeY,
                  float ridgeZ, float sPerUnit, float tPerUnit, float panel, uint8_t shade) {
    const float dy = ridgeY - eaveY, dz = ridgeZ - eaveZ;
    const float slope = std::sqrt(dy * dy + dz * dz);
    if (!(slope > 0.0F) || !(x1 > x0)) return;
    // the face's normal: (0, -dz, dy) up and away from the ridge
    const float ny = -dz / slope, nz = dy / slope;
    const int across = std::max(1, static_cast<int>(std::ceil((x1 - x0) / panel)));
    const int up = std::max(1, static_cast<int>(std::ceil(slope / panel)));
    for (int i = 0; i < across; ++i)
        for (int j = 0; j < up; ++j) {
            const float xa = x0 + (x1 - x0) * static_cast<float>(i) / across;
            const float xb = x0 + (x1 - x0) * static_cast<float>(i + 1) / across;
            const float fa = static_cast<float>(j) / up, fb = static_cast<float>(j + 1) / up;
            const float width = xb - xa, length = slope / up;
            const auto corner = [&](float x, float f, float s, float t) {
                TownVertex v{};
                v.Position[0] = x, v.Position[1] = eaveY + dy * f, v.Position[2] = eaveZ + dz * f;
                v.Normal[0] = 0, v.Normal[1] = static_cast<int8_t>(std::lround(ny * 127.0F));
                v.Normal[2] = static_cast<int8_t>(std::lround(nz * 127.0F));
                v.Colour[0] = v.Colour[1] = v.Colour[2] = shade, v.Colour[3] = 255U;
                v.Uv[0] = ClampUv(s), v.Uv[1] = ClampUv(t);
                return v;
            };
            const TownVertex a = corner(xa, fa, 0.0F, 0.0F), b = corner(xb, fa, width * sPerUnit, 0.0F),
                             c = corner(xb, fb, width * sPerUnit, length * tPerUnit),
                             d = corner(xa, fb, 0.0F, length * tPerUnit);
            out.insert(out.end(), {a, b, c, a, c, d});
        }
}

// Paving as the alley's: tiles of tileX x tileZ world units, each one repeat of the texture (s 258..
// 32767 across, t 258..16512 along, as its own), facing up
void AddFloorTiles(std::vector<TownVertex> &out, float x0, float x1, float z0, float z1, float y, float tileX,
                   float tileZ, uint8_t shade) {
    for (float x = x0; x < x1 - 0.5F; x += tileX)
        for (float z = z0; z < z1 - 0.5F; z += tileZ) {
            const float xb = std::min(x + tileX, x1), zb = std::min(z + tileZ, z1);
            const auto corner = [&](float px, float pz, float s, float t) {
                TownVertex v{};
                v.Position[0] = px, v.Position[1] = y, v.Position[2] = pz;
                v.Normal[0] = 0, v.Normal[1] = 127, v.Normal[2] = 0;
                v.Colour[0] = v.Colour[1] = v.Colour[2] = shade, v.Colour[3] = 255U;
                v.Uv[0] = ClampUv(s), v.Uv[1] = ClampUv(t);
                return v;
            };
            const float s1 = 258.0F + (32767.0F - 258.0F) * (xb - x) / tileX;
            const float t1 = 258.0F + (16512.0F - 258.0F) * (zb - z) / tileZ;
            const TownVertex a = corner(x, z, 258.0F, 258.0F), b = corner(x, zb, 258.0F, t1), c = corner(xb, zb, s1, t1),
                             d = corner(xb, z, s1, 258.0F);
            out.insert(out.end(), {a, b, c, a, c, d});   // Normal up
        }
}

// A roof over a wall: its eave `overhang` out from the wall's top line (from `start` along `along`
// for `width`), rising `rise` to a ridge `depth` behind the wall; tiles in panels as AddRoofSlope's
void AddRoof(std::vector<TownVertex> &out, const Vec &start, const Vec &along, float width, const Vec &outward,
             float rise, float depth, float overhang, float sPerUnit, float tPerUnit, float panel, uint8_t shade) {
    const Vec r{-outward[0] * (depth + overhang), rise, -outward[2] * (depth + overhang)};
    const float slope = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    // along x r: up and out from the ridge
    Vec n{along[1] * r[2] - along[2] * r[1], along[2] * r[0] - along[0] * r[2], along[0] * r[1] - along[1] * r[0]};
    const float nl = std::sqrt(Dot(n, n));
    if (!(nl > 0.0F) || !(width > 0.0F)) return;
    for (float &c : n) c /= nl;
    const int across = std::max(1, static_cast<int>(std::ceil(width / panel)));
    const int up = std::max(1, static_cast<int>(std::ceil(slope / panel)));
    for (int i = 0; i < across; ++i)
        for (int j = 0; j < up; ++j) {
            const float fa = static_cast<float>(i) / across, fb = static_cast<float>(i + 1) / across;
            const float ga = static_cast<float>(j) / up, gb = static_cast<float>(j + 1) / up;
            const float w = width / across, l = slope / up;
            const auto corner = [&](float f, float g, float s, float t) {
                TownVertex v{};
                for (int k = 0; k < 3; ++k) {
                    v.Position[k] = start[k] + outward[k] * overhang + along[k] * width * f + r[k] * g;
                    v.Normal[k] = static_cast<int8_t>(std::lround(n[k] * 127.0F));
                }
                v.Colour[0] = v.Colour[1] = v.Colour[2] = shade, v.Colour[3] = 255U;
                v.Uv[0] = ClampUv(s), v.Uv[1] = ClampUv(t);
                return v;
            };
            const TownVertex a = corner(fa, ga, 0.0F, 0.0F), b = corner(fb, ga, w * sPerUnit, 0.0F),
                             c = corner(fb, gb, w * sPerUnit, l * tPerUnit), d = corner(fa, gb, 0.0F, l * tPerUnit);
            out.insert(out.end(), {a, b, c, a, c, d});
        }
}

// A wall front copied from one of the scene's walls (its triangles in `box`, from each of `draws`, in
// their own draws) onto another wall
struct SceneDraw {
    uint64_t Hash;
    uint32_t Count;
};
void AddFrontCopy(std::vector<TownPiece> &list, int scene, const std::vector<SceneDraw> &draws,
                  const std::array<float, 6> &box, const WallFrame &source, const WallFrame &target, float scaleAlong,
                  float scaleUp, const std::array<float, 6> &exclude = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F}) {
    for (const auto &draw : draws) {
        TownPiece piece{scene, draw.Hash, draw.Count, {}, {}};
        TownCopy copy;
        copy.Box = box;
        copy.Exclude = exclude;
        copy.Source = source, copy.Target = target;
        copy.ScaleAlong = scaleAlong, copy.ScaleUp = scaleUp;
        piece.Copies.push_back(std::move(copy));
        list.push_back(std::move(piece));
    }
}

// The back alley (scene 30 by day): the alley wraps round a block (the market houses' backs, x
// -440..441, z 361..1178) and runs north up two arms to the market (its exits: the paving ends at
// z 200, x -640..-320 and 400..800) - and around the arms' ends, nothing: the view at the end of
// either arm is the sky.
struct AlleyProps {   // the alley's own props' draws (the dog house's wall: x 658.3, facing west)
    SceneDraw DoorFrame;   // its recessed doorway's frame
    SceneDraw Atlas;       // its window's planter (and by day its lantern)
    SceneDraw Lantern;     // its lantern (by night a lit one, a draw of its own)
    SceneDraw Props;       // barrels and crates (and the planter's ends)
    SceneDraw Flowers;     // flowers and greenery
    SceneDraw Windows;     // shuttered windows
    SceneDraw Shadows;     // their shadows (translucent)
    SceneDraw Timber;      // beams (the plank door)
};
struct AlleyVersion {
    int Scene;
    AlleyProps Prop;
    SceneDraw Tiles;                  // the red tiles (its roofs)
    SceneDraw Paving;                 // the arms' paving
    SceneDraw LowerPlaster;           // the block's plaster: to y 137.6, and above (in large panels -
    SceneDraw UpperPlaster;           // each front's own made: 13 s, 13.6 / 12.7 t a unit as the block's)
    std::vector<SceneDraw> Front;     // the block's west front's details: beams, windows, sills, shadows
    float Light = 1.0F;               // the shade of what is made (not copied): 1 by day, less by night
};
void AddAlley(std::vector<TownPiece> &list, const AlleyVersion &alley) {
    const size_t first = list.size();
    // The block has its walls, gable ends and the fascia of a roof - eaves y 358 at z 1211, ridge 682
    // at z 606 - but no roof. Its two slopes, in the alley's own tiles (41 s and 53 t a unit as its
    // roofs), the north one down to the north wall (y 335 at z 340).
    TownPiece roofs{alley.Scene, alley.Tiles.Hash, alley.Tiles.Count, {}, {}};
    AddRoofSlope(roofs.Triangles, -449.0F, 453.0F, 358.0F, 1211.0F, 682.0F, 606.0F, 41.0F, 53.0F, 450.0F, 190U);
    AddRoofSlope(roofs.Triangles, -449.0F, 453.0F, 335.0F, 340.0F, 682.0F, 606.0F, 41.0F, 53.0F, 450.0F, 170U);
    // Each arm's end closed as the alley turning a corner, in the style of the adjoining scene: its
    // paving 230 units on, a house front across its end and fronts down its open sides, with roofs -
    // the block's own west front (x -440, facing west: two storeys, barred windows above, up to y 330)
    // copied, z from 600.
    const WallFrame westFront{{-440.0F, 0.0F, 600.0F}, {0, 0, 1}, {-1, 0, 0}};
    TownPiece lower{alley.Scene, alley.LowerPlaster.Hash, alley.LowerPlaster.Count, {}, {}};
    TownPiece upper{alley.Scene, alley.UpperPlaster.Hash, alley.UpperPlaster.Count, {}, {}};
    // A lone plaster sheet standing in the east arm (x 596 from z 470 to 564, 278 high) is built for
    // the fixed camera and is a flat panel in the open in first person: left out.
    lower.Hide.push_back({590.0F, 602.0F, -5.0F, 300.0F, 465.0F, 570.0F});
    upper.Hide.push_back({590.0F, 602.0F, -5.0F, 300.0F, 465.0F, 570.0F});
    // A front: its copied details, its plaster - with, where given, a doorway left open in its lower
    // storey, `doorFrom`..`doorTo` along it and `doorTop` high - and its roof
    const auto front = [&](const WallFrame &target, float width, float height, float doorFrom = 0.0F,
                           float doorTo = 0.0F, float doorTop = 0.0F) {
        const float scaleUp = height / 330.0F;
        const bool door = doorTo > doorFrom;
        AddFrontCopy(list, alley.Scene, alley.Front, {-470.0F, -425.0F, -5.0F, 335.0F, 600.0F, 600.0F + width},
                     westFront, target, 1.0F, scaleUp,
                     door ? std::array<float, 6>{-470.0F, -425.0F, -5.0F, doorTop + 4.0F, 600.0F + doorFrom - 4.0F,
                                                 600.0F + doorTo + 4.0F}
                          : std::array<float, 6>{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F});
        // its plaster: the lower storey to 137.6 (scaled), the upper above
        const float split = 137.6F * scaleUp;
        Vec end{};
        for (int k = 0; k < 3; ++k) end[k] = target.Origin[k] + target.Along[k] * width;
        const Vec &o = target.Origin;
        const auto at = [&](float along, float y) {
            return Vec{o[0] + target.Along[0] * along, y, o[2] + target.Along[2] * along};
        };
        const WallMapping lowerMap{13.0F, 0.0F, 13.6F / scaleUp, 17.0F};
        if (door) {
            AddWallPolygon(lower.Triangles, {at(0.0F, 0.0F), at(doorFrom, 0.0F), at(doorFrom, split), at(0.0F, split)},
                           target.Outward, o, target.Along, lowerMap, 150U);
            AddWallPolygon(lower.Triangles, {at(doorTo, 0.0F), at(width, 0.0F), at(width, split), at(doorTo, split)},
                           target.Outward, o, target.Along, lowerMap, 150U);
            AddWallPolygon(lower.Triangles,
                           {at(doorFrom, doorTop), at(doorTo, doorTop), at(doorTo, split), at(doorFrom, split)},
                           target.Outward, o, target.Along, lowerMap, 150U);
        } else {
            AddWallPolygon(lower.Triangles, {{o[0], 0.0F, o[2]}, {end[0], 0.0F, end[2]}, {end[0], split, end[2]},
                                             {o[0], split, o[2]}},
                           target.Outward, o, target.Along, lowerMap, 150U);
        }
        AddWallPolygon(upper.Triangles, {{o[0], split, o[2]}, {end[0], split, end[2]}, {end[0], height, end[2]},
                                         {o[0], height, o[2]}},
                       target.Outward, o, target.Along, {13.0F, 0.0F, 12.7F / scaleUp, 146.0F}, 150U);
        AddRoof(roofs.Triangles, {target.Origin[0], height, target.Origin[2]}, target.Along, width, target.Outward,
                230.0F, 260.0F, 0.0F, 41.0F, 53.0F, 450.0F, 180U);
    };
    TownPiece paving{alley.Scene, alley.Paving.Hash, alley.Paving.Count, {}, {}};
    // The west arm (x -640..-320): its end at z -30 across x -700..-260, its west side x -605 (the
    // low wall there, z 364..547, roofed with it), its east side x -320 up to the block (z 361)
    // The alley is a U bend from the Market square and back, so each arm's mouth stays open - no
    // paving on, no front across it or down its sides: the Market itself is drawn past it, TownLinks.
    // kClosedEnds (off) closes them instead.
    constexpr bool kClosedEnds = false;
    if (kClosedEnds) {
        AddFloorTiles(paving.Triangles, -640.0F, -320.0F, -30.0F, 200.0F, 0.0F, 160.0F, 85.7F, 120U);
        // Its end's ground floor: a doorway left open for the service door, x -523..-436 to 112.7
        front({{-700.0F, 0.0F, -30.0F}, {1, 0, 0}, {0, 0, 1}}, 440.0F, 330.0F, 177.0F, 264.0F, 112.7F);
        front({{-605.0F, 0.0F, 364.0F}, {0, 0, -1}, {1, 0, 0}}, 394.0F, 274.0F);
    }
    AddRoof(roofs.Triangles, {-605.0F, 274.0F, 547.0F}, {0, 0, -1}, 183.0F, {1, 0, 0}, 230.0F, 260.0F, 0.0F, 41.0F,
            53.0F, 450.0F, 180U);
    if (kClosedEnds) front({{-320.0F, 0.0F, -30.0F}, {0, 0, 1}, {-1, 0, 0}}, 391.0F, 330.0F);
    // ... and the slit between the outer houses' corner (x -659, z 545) and that low wall's end (x
    // -605): plain plaster facing down the arm
    AddWallPolygon(lower.Triangles, {{-662.0F, 0.0F, 545.0F}, {-605.0F, 0.0F, 545.0F}, {-605.0F, 137.6F, 545.0F},
                                     {-662.0F, 137.6F, 545.0F}},
                   {0, 0, 1}, {-662.0F, 0.0F, 545.0F}, {1, 0, 0}, {13.0F, 0.0F, 13.6F, 17.0F}, 150U);
    AddWallPolygon(upper.Triangles, {{-662.0F, 137.6F, 545.0F}, {-605.0F, 137.6F, 545.0F}, {-605.0F, 274.0F, 545.0F},
                                     {-662.0F, 274.0F, 545.0F}},
                   {0, 0, 1}, {-662.0F, 0.0F, 545.0F}, {1, 0, 0}, {13.0F, 0.0F, 12.7F, 146.0F}, 150U);
    // The east arm (x 400..800 at its end, a thin planted wall at x 652 from z 534 to 915, houses
    // from z 915, nothing east of x 800): its end at z -30 across x 360..840, its east side x 800 the
    // whole way down (two fronts), its west side x 400 up to the block (z 375)
    if (kClosedEnds) {
        AddFloorTiles(paving.Triangles, 400.0F, 800.0F, -30.0F, 200.0F, 0.0F, 160.0F, 85.7F, 120U);
        front({{360.0F, 0.0F, -30.0F}, {1, 0, 0}, {0, 0, 1}}, 480.0F, 330.0F);
        front({{800.0F, 0.0F, -30.0F}, {0, 0, 1}, {-1, 0, 0}}, 580.0F, 330.0F);
    } else {
        // Its east side from the alley's own ground's edge, z 200, not out into the square
        front({{800.0F, 0.0F, 200.0F}, {0, 0, 1}, {-1, 0, 0}}, 350.0F, 330.0F);
    }
    front({{800.0F, 0.0F, 550.0F}, {0, 0, 1}, {-1, 0, 0}}, 580.0F, 330.0F);
    if (kClosedEnds) front({{400.0F, 0.0F, 375.0F}, {0, 0, -1}, {1, 0, 0}}, 405.0F, 330.0F);

    // Props for the west arm. Far wall: a doorway and its lantern. Right wall: barrels and
    // crates. Left wall: an upper window, shuttered, over a flower box. Along the wall bases:
    // weeds and a gutter. All are the alley's own props, copied from the dog
    // house's wall (x 658.3, facing west: its doorway z 696..783, the lantern by it, its upper windows
    // with planters) and the barrels and crates by the west arm's houses
    const auto &p = alley.Prop;
    const WallFrame dogWall{{658.3F, 0.0F, 696.0F}, {0, 0, 1}, {-1, 0, 0}};
    // The far wall: the doorway's frame (its posts, lintel and recess, 11 deep) in the opening left
    // for it, the lantern beside it, and a plank door at the recess's back
    const WallFrame farDoor{{-523.0F, 0.0F, -30.0F}, {1, 0, 0}, {0, 0, 1}};
    if (kClosedEnds) {
        AddFrontCopy(list, alley.Scene, {p.DoorFrame}, {655.0F, 672.0F, -2.0F, 115.0F, 694.0F, 786.0F}, dogWall,
                     farDoor, 1.0F, 1.0F);
        AddFrontCopy(list, alley.Scene, {p.Lantern}, {626.0F, 660.0F, 66.0F, 114.0F, 783.0F, 800.0F}, dogWall, farDoor,
                     1.0F, 1.0F);
    }
    if (kClosedEnds) {
        TownPiece planks{alley.Scene, p.Timber.Hash, p.Timber.Count, {}, {}};
        constexpr float kLeft = -508.0F, kRight = -450.0F, kHeight = 99.4F, kZ = -40.0F;
        constexpr int kPlanks = 4;
        for (int i = 0; i < kPlanks; ++i) {
            const float x0 = kLeft + (kRight - kLeft) * static_cast<float>(i) / kPlanks;
            const float x1 = kLeft + (kRight - kLeft) * static_cast<float>(i + 1) / kPlanks;
            const auto corner = [&](float x, float y, int16_t s, int16_t t) {
                TownVertex v{};
                v.Position[0] = x, v.Position[1] = y, v.Position[2] = kZ;
                v.Normal[0] = 0, v.Normal[1] = 0, v.Normal[2] = 127;
                v.Colour[0] = v.Colour[1] = v.Colour[2] = 130U, v.Colour[3] = 255U;
                v.Uv[0] = s, v.Uv[1] = t;
                return v;
            };
            const TownVertex a = corner(x0, 0.0F, 250, 63), b = corner(x1, 0.0F, 7754, 63),
                             c = corner(x1, kHeight, 7754, 7950), d = corner(x0, kHeight, 250, 7950);
            planks.Triangles.insert(planks.Triangles.end(), {a, b, c, a, c, d});   // Facing the alley, +z
        }
        list.push_back(std::move(planks));
    }
    // The left (west) wall's upper floor: the dog house's upper-left window - its shutters, planter
    // and flowers, their shadows - at z 433..481 (1.5 proud of the wall's plaster)
    const WallFrame leftWindow{{-603.5F, 0.0F, 500.0F}, {0, 0, -1}, {1, 0, 0}};
    AddFrontCopy(list, alley.Scene, {p.Windows}, {652.0F, 661.0F, 128.0F, 198.0F, 712.0F, 766.0F}, dogWall,
                 leftWindow, 1.0F, 1.0F);
    AddFrontCopy(list, alley.Scene, {p.Atlas}, {626.0F, 657.0F, 124.0F, 153.0F, 706.0F, 753.0F}, dogWall,
                 leftWindow, 1.0F, 1.0F);
    AddFrontCopy(list, alley.Scene, {p.Props}, {640.0F, 653.0F, 129.0F, 141.0F, 719.0F, 751.0F}, dogWall,
                 leftWindow, 1.0F, 1.0F);
    AddFrontCopy(list, alley.Scene, {p.Flowers}, {638.0F, 657.0F, 122.0F, 142.0F, 718.0F, 760.0F}, dogWall,
                 leftWindow, 1.0F, 1.0F);
    AddFrontCopy(list, alley.Scene, {p.Shadows}, {652.0F, 661.0F, 108.0F, 198.0F, 702.0F, 765.0F}, dogWall,
                 leftWindow, 1.0F, 1.0F);
    // The right wall (the block's west wall, x -440) midway: the barrels and crates that stand by the
    // west arm's houses (x -660..-580, z 600..710, against x -659) moved against it, z 408..520 -
    // mirrored across the arm, not turned round: the models are built only on the sides the 3DS camera
    // sees, and so keep those sides towards the south, where they are seen from. Each prop is handled
    // on its own: each crate and bottle gets a twin turned half round about its middle that makes its
    // other side; the four barrels, touching (a twin of the group would not land on them), are drawn
    // from both sides; the floor's hatch stays as it is
    {
        TownPiece props{alley.Scene, p.Props.Hash, p.Props.Count, {}, {}};
        const WallFrame from{{-659.0F, 0.0F, 712.0F}, {0, 0, -1}, {1, 0, 0}};
        const WallFrame to{{-440.0F, 0.0F, 520.0F}, {0, 0, -1}, {-1, 0, 0}};
        constexpr std::array<float, 6> kNone{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F};
        // The lower crate stands turned, its lid at y 32.4 the footprint x -654.4..-631, z 599..616.9;
        // the upper one's base at 32.5; a small bottle leans on the lower one's corner
        constexpr std::array<float, 6> kLowerCrate{-655.5F, -625.0F, -1.0F, 32.45F, 597.0F, 621.5F};
        constexpr std::array<float, 6> kUpperCrate{-655.5F, -628.0F, 32.45F, 65.5F, 601.0F, 631.0F};
        constexpr std::array<float, 6> kSmallBottle{-631.5F, -625.0F, -1.0F, 22.0F, 615.2F, 621.5F};
        constexpr float kMiddle = std::numeric_limits<float>::quiet_NaN();
        struct Prop {
            std::array<float, 6> Box, Exclude, Exclude2;
            bool BothSides, Twin;
            float TwinX, TwinZ;
        };
        const Prop items[] = {
            {{-656.0F, -624.5F, -1.0F, 66.0F, 597.0F, 673.5F}, kLowerCrate, kUpperCrate, true, false, kMiddle, 0.0F},  // barrels
            {kLowerCrate, kSmallBottle, kNone, false, true, -642.7F, 608.0F},                                         // a crate
            {kUpperCrate, kNone, kNone, false, true, kMiddle, 0.0F},                                                  // one on it
            {kSmallBottle, kNone, kNone, false, true, kMiddle, 0.0F},                                                 // a bottle by it
            {{-661.0F, -624.0F, -1.0F, 45.0F, 673.0F, 711.0F}, kNone, kNone, false, true, kMiddle, 0.0F},            // the crate by them
            {{-624.0F, -579.0F, -2.0F, 2.0F, 599.0F, 644.0F}, kNone, kNone, false, false, kMiddle, 0.0F},            // the hatch
            {{-627.0F, -618.0F, -1.0F, 23.0F, 654.0F, 664.0F}, kNone, kNone, false, true, kMiddle, 0.0F},            // a bottle
            {{-640.0F, -632.0F, 43.0F, 67.0F, 695.0F, 703.0F}, kNone, kNone, false, true, kMiddle, 0.0F}};           // one on the crate
        for (const auto &item : items) {
            TownCopy copy;
            copy.Box = item.Box;
            copy.Exclude = item.Exclude, copy.Exclude2 = item.Exclude2;
            copy.Source = from, copy.Target = to;
            copy.BothSides = item.BothSides, copy.Twin = item.Twin;
            copy.TwinX = item.TwinX, copy.TwinZ = item.TwinZ;
            props.Copies.push_back(std::move(copy));
        }
        list.push_back(std::move(props));
        // ... and the same props where they stand in the west arm: each crate and bottle given its twin
        // there, the barrels their back sides
        TownPiece own{alley.Scene, p.Props.Hash, p.Props.Count, {}, {}};
        const WallFrame here{{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
        for (const auto &item : items) {
            if (!item.BothSides && !item.Twin) continue;   // The hatch: flat on the floor
            TownCopy copy;
            copy.Box = item.Box;
            copy.Exclude = item.Exclude, copy.Exclude2 = item.Exclude2;
            copy.Source = copy.Target = here;
            copy.BothSides = item.BothSides, copy.SkipOriginal = item.BothSides;
            copy.TwinOnly = item.Twin;
            copy.TwinX = item.TwinX, copy.TwinZ = item.TwinZ;
            own.Copies.push_back(std::move(copy));
        }
        list.push_back(std::move(own));
    }
    // Along the wall bases: a drainage channel (a darker run of the paving, 14 wide, a little above it)
    // and sparse weeds (the planters' greenery, set on the ground)
    {
        const auto channel = [&](float x0, float x1, float z0, float z1) {
            const auto corner = [&](float x, float z, float s, float t) {
                TownVertex v{};
                v.Position[0] = x, v.Position[1] = 0.9F, v.Position[2] = z;
                v.Normal[0] = 0, v.Normal[1] = 127, v.Normal[2] = 0;
                v.Colour[0] = v.Colour[1] = v.Colour[2] = 40U, v.Colour[3] = 255U;
                v.Uv[0] = ClampUv(s), v.Uv[1] = ClampUv(t);
                return v;
            };
            for (float z = z0; z < z1 - 0.5F; z += 171.0F) {
                const float zb = std::min(z + 171.0F, z1);
                const float t1 = 258.0F + (zb - z) / 171.0F * 16254.0F;
                const TownVertex a = corner(x0, z, 12000.0F, 4000.0F), b = corner(x0, zb, 12000.0F, 4000.0F + (t1 - 258.0F)),
                                 c = corner(x1, zb, 14500.0F, 4000.0F + (t1 - 258.0F)), d = corner(x1, z, 14500.0F, 4000.0F);
                paving.Triangles.insert(paving.Triangles.end(), {a, b, c, a, c, d});
            }
        };
        channel(-605.0F, -591.0F, kClosedEnds ? -30.0F : 364.0F, 547.0F);   // the left wall's base
        channel(-454.0F, -440.0F, 361.0F, 639.0F);                           // the right wall's: the block
        if (kClosedEnds) channel(-334.0F, -320.0F, -30.0F, 361.0F);          // ... and the front beyond it
        const WallFrame planterGreen{{658.3F, 122.0F, 696.0F}, {0, 0, 1}, {-1, 0, 0}};
        const auto weeds = [&](const WallFrame &base) {
            AddFrontCopy(list, alley.Scene, {p.Flowers}, {638.0F, 657.0F, 122.0F, 142.0F, 718.0F, 740.0F},
                         planterGreen, base, 1.0F, 1.0F);
        };
        if (kClosedEnds) {
            weeds({{-605.0F, 0.0F, 300.0F}, {0, 0, -1}, {1, 0, 0}});
            weeds({{-605.0F, 0.0F, 90.0F}, {0, 0, -1}, {1, 0, 0}});
            weeds({{-320.0F, 0.0F, 160.0F}, {0, 0, 1}, {-1, 0, 0}});
        }
        weeds({{-440.0F, 0.0F, 560.0F}, {0, 0, 1}, {-1, 0, 0}});
    }
    list.push_back(std::move(paving));
    list.push_back(std::move(roofs));
    list.push_back(std::move(lower));
    list.push_back(std::move(upper));
    // What is made here, not copied, lit for the time: its shades by the version's light
    for (size_t i = first; i < list.size(); ++i) {
        const auto dim = [&](TownVertex &v) {
            for (int k = 0; k < 3; ++k) v.Colour[k] = static_cast<uint8_t>(std::lround(v.Colour[k] * alley.Light));
        };
        for (auto &v : list[i].Triangles) dim(v);
        for (auto &copy : list[i].Copies)
            for (auto &v : copy.Extra) dim(v);
    }
}

// The market's raised flower beds along the street to the castle (x 60..92, 19.1 high: four,
// 60 long, from z -170, -290, -410 and -599.2 north): only their south and west sides were built,
// the ones the fixed camera saw. Each bed's sides turned half round about its middle give its north
// and east ones (its top left out of the turn).
void AddMarketBeds(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    const WallFrame same{{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    TownPiece piece{scene, texture, count, {}, {}};
    for (const float south : {-170.0F, -290.0F, -410.0F, -599.2F}) {
        TownCopy copy{};
        copy.Box = {55.0F, 95.0F, -1.0F, 20.0F, south - 61.0F, south + 1.0F};
        copy.Exclude = {55.0F, 95.0F, 18.5F, 20.0F, south - 61.0F, south + 1.0F};   // Its top
        copy.Source = copy.Target = same;
        copy.TwinOnly = true;
        piece.Copies.push_back(copy);
    }
    list.push_back(std::move(piece));
}

// The Temple of Time's front over its door (scenes 35, 36, 37): the wall above the doorway's arch
// starts at y 600 (only side pieces and a pillar below it), so the sky shows through over the arch.
// Filled just in front of that face (x 1330), from the arch's curve up to 600 and either side of
// it, in the temple's own brick (as the face's side pieces: s 30.76 a unit along z from 6000 at
// z -1095, t 40.55 a unit up).
void AddTempleDoorFill(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    TownPiece piece{scene, texture, count, {}, {}};
    // Shaded as the front's own bricks round the doorway: by night a flat day shade stands out bright
    piece.ShadeMatch = true;
    piece.ShadeFrom = {1250.0F, 1420.0F, 100.0F, 460.0F, -1360.0F, -1000.0F};
    float kX = 1329.5F, kTop = 600.0F;
    const Vec outward{-1.0F, 0.0F, 0.0F}, along{0.0F, 0.0F, 1.0F};
    const WallMapping map{30.76F, 6000.0F, 40.55F, -23315.0F};
    const auto quad = [&](float z0, float y0, float z1, float y1) {
        AddWallPolygon(piece.Triangles, {{kX, y0, z0}, {kX, y1, z1}, {kX, kTop, z1}, {kX, kTop, z0}}, outward,
                       {kX, 0.0F, -1095.0F}, along, map, 130U);
    };
    quad(-1290.0F, 300.0F, -1265.0F, 300.0F);   // Beside the arch
    quad(-1095.0F, 300.0F, -1070.0F, 300.0F);
    // Over it: its curve, from its springing either side to its crown
    const std::array<std::pair<float, float>, 9> arch{{{-1265.0F, 316.0F}, {-1256.0F, 348.0F}, {-1241.0F, 370.0F},
                                                       {-1211.0F, 388.0F}, {-1180.0F, 394.0F}, {-1149.0F, 388.0F},
                                                       {-1119.0F, 370.0F}, {-1104.0F, 348.0F}, {-1095.0F, 316.0F}}};
    for (size_t i = 0; i + 1 < arch.size(); ++i)
        quad(arch[i].first, arch[i].second, arch[i + 1].first, arch[i + 1].second);
    // ... the same just past the passage's far arch (its end wall is left out for the hall's picture,
    // so the sky shows over the arch), up to the ceiling below
    kX = 1645.0F, kTop = 580.0F;
    quad(-1328.0F, 110.0F, -1248.6F, 110.0F);
    quad(-1111.4F, 110.0F, -1032.0F, 110.0F);
    const std::array<std::pair<float, float>, 6> farArch{{{-1248.6F, 285.7F}, {-1237.3F, 308.3F}, {-1213.6F, 327.4F},
                                                          {-1146.9F, 327.4F}, {-1122.7F, 308.3F}, {-1111.4F, 285.7F}}};
    for (size_t i = 0; i + 1 < farArch.size(); ++i)
        quad(farArch[i].first, farArch[i].second, farArch[i + 1].first, farArch[i + 1].second);
    // ... and the passage's vault never closes at its crown (its halves end at y 573), so the sky shows
    // through the slit above the doorway - a ceiling just over it, the length of the passage, facing down
    {
        constexpr float kY = 579.0F, kX0 = 1300.0F, kX1 = 1765.0F, kZ0 = -1328.0F, kZ1 = -1032.0F;   // Wall to wall
        const auto corner = [&](float x, float z) {
            TownVertex v{};
            v.Position[0] = x, v.Position[1] = kY, v.Position[2] = z;
            v.Normal[1] = -127;
            v.Colour[0] = v.Colour[1] = v.Colour[2] = 90U, v.Colour[3] = 255U;
            v.Uv[0] = ClampUv(6000.0F + 30.76F * (z + 1095.0F));
            v.Uv[1] = ClampUv(-6256.0F + 40.55F * (x - kX0));
            return v;
        };
        for (const auto &v : {corner(kX0, kZ0), corner(kX1, kZ1), corner(kX0, kZ1), corner(kX0, kZ0), corner(kX1, kZ0),
                              corner(kX1, kZ1)})
            piece.Triangles.push_back(v);
    }
    list.push_back(std::move(piece));
}

// The Market Entrance's west yard (x -896..-180, z 2258..2746: the floor there, west of the street by
// the gate) is open on three sides to nothing - the fixed camera never looks that way. The town
// wall closes it, in the wall's own stone (its inner face at z 2685.9 stops at x -662.2: s 22.8 a
// unit going west from 22604 there, t 13.41 a unit up from 14), 269.7 high as that face: on along
// z 2685.9 to x -900, up the yard's west side (x -896), along its north side (z 2258) to the
// street's floor (x -489), and back to the lone house (to z 2155). Their feet 30 below the ground.
void AddEntranceTownWall(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count, uint8_t shade) {
    constexpr float kTop = 269.7F, kFoot = -30.0F, kS = 22.8F, kT = 13.41F;
    TownPiece piece{scene, texture, count, {}, {}};
    // A wall from `from` to `to` (x, z), facing along x up, its texture's s from `s0` at `from`
    const auto wall = [&](float x0, float z0, float x1, float z1, float s0) {
        const float dx = x1 - x0, dz = z1 - z0, length = std::sqrt(dx * dx + dz * dz);
        const Vec along{dx / length, 0.0F, dz / length};
        const Vec outward{-along[2], 0.0F, along[0]};   // Along x up
        AddWallPolygon(piece.Triangles, {{x0, kFoot, z0}, {x1, kFoot, z1}, {x1, kTop, z1}, {x0, kTop, z0}}, outward,
                       {x0, 0.0F, z0}, along, {kS, s0, kT, 14.0F}, shade);
    };
    wall(-662.2F, 2685.9F, -900.0F, 2685.9F, 22604.0F);   // On from the wall's own face, facing north
    wall(-896.0F, 2689.0F, -896.0F, 2254.0F, 0.0F);       // The west side, facing east
    wall(-900.0F, 2258.0F, -489.0F, 2258.0F, 0.0F);       // The north side, facing south
    wall(-489.0F, 2258.0F, -489.0F, 2155.0F, 0.0F);       // Back to the house, facing east
    list.push_back(std::move(piece));
}

// The Market Entrance's raised flower beds (26 high, 40.9 wide, 81.7 long): three either side of
// the street, x -284.1..-243.2 and 239.1..280, from z 2267.2, 2362 and 2456.2. Built only on their
// north and west sides (the first on the west only on its north side): each bed's sides turned half
// round about its middle give its south and east ones; that first one's west side is its
// neighbour's moved up the row (and turned, its east side).
void AddEntranceBeds(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    const WallFrame same{{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    TownPiece piece{scene, texture, count, {}, {}};
    for (const float west : {-284.1F, 239.1F})
        for (const float north : {2267.2F, 2362.0F, 2456.2F}) {
            TownCopy copy{};
            copy.Box = {west - 1.0F, west + 42.0F, -1.0F, 27.0F, north - 1.0F, north + 82.7F};
            copy.Exclude = {west - 1.0F, west + 42.0F, 25.0F, 27.0F, north - 1.0F, north + 82.7F};   // Its top
            copy.Source = copy.Target = same;
            copy.TwinOnly = true;
            piece.Copies.push_back(copy);
        }
    TownCopy first{};
    first.Box = {-285.0F, -283.0F, -1.0F, 27.0F, 2361.0F, 2444.7F};   // The next bed's west side
    first.Exclude = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F};
    first.Source = {{0.0F, 0.0F, 2362.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    first.Target = {{0.0F, 0.0F, 2267.2F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    first.Twin = true, first.TwinX = -263.65F, first.TwinZ = 2402.85F;
    piece.Copies.push_back(first);
    list.push_back(std::move(piece));
}

// The back alley's barrels by the east arm's west wall (x 441.8..466.5, z 588..685, two of them):
// round in z (radius 24) but only 12 deep in x either side of their axis (x 454) - built thin for
// the fixed camera, slabs seen from the side. Each drawn again twice as deep about that axis (the
// thin one inside it): round.
void AddAlleyBarrels(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    const WallFrame axis{{454.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    TownPiece piece{scene, texture, count, {}, {}};
    TownCopy copy{};
    copy.Box = {440.0F, 468.0F, -1.0F, 51.0F, 586.0F, 687.0F};
    copy.Exclude = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F};
    copy.Source = copy.Target = axis;
    copy.ScaleAlong = 2.0F;
    piece.Copies.push_back(copy);
    list.push_back(std::move(piece));
}

// The Temple of Time's precinct (scenes 35, 36, 37) closed in: its ground runs out to the horizon on
// every side but the market's. A tall wall of the Temple's own brick (the front's: s 30.76 a unit
// along, t 40.55 a unit up) round the floor's edges, inside the market's view of it (its neighbour
// box, the Temple's frame x 600..3180, z -2870..-310): the east side (x 3150), the north (z -2850),
// the west north of the market (x 420, z -2850..-1950) and, outside that box, the south strip beyond
// the railing (z -20). Both faces (seen from the square and over it from the market), 550 high from
// 40 under the ground, in pieces at most 900 long (the texture's s kept in range).
void AddTemplePrecinctWalls(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    TownPiece piece{scene, texture, count, {}, {}};
    piece.ShadeMatch = true;
    piece.ShadeFrom = {1250.0F, 1420.0F, 100.0F, 460.0F, -1360.0F, -1000.0F};
    constexpr float kTop = 550.0F, kFoot = -40.0F, kPiece = 900.0F;
    const auto wall = [&](float x0, float z0, float x1, float z1, float top = kTop) {
        const float dx = x1 - x0, dz = z1 - z0, length = std::sqrt(dx * dx + dz * dz);
        const int pieces = std::max(1, static_cast<int>(std::ceil(length / kPiece)));
        const Vec along{dx / length, 0.0F, dz / length};
        for (int i = 0; i < pieces; ++i) {
            const float a = static_cast<float>(i) / pieces, b = static_cast<float>(i + 1) / pieces;
            const Vec p0{x0 + dx * a, 0.0F, z0 + dz * a}, p1{x0 + dx * b, 0.0F, z0 + dz * b};
            for (const float side : {1.0F, -1.0F}) {
                const Vec outward{-along[2] * side, 0.0F, along[0] * side};
                const std::vector<Vec> quad =
                    side > 0.0F ? std::vector<Vec>{{p0[0], kFoot, p0[2]}, {p1[0], kFoot, p1[2]}, {p1[0], top, p1[2]}, {p0[0], top, p0[2]}}
                                : std::vector<Vec>{{p1[0], kFoot, p1[2]}, {p0[0], kFoot, p0[2]}, {p0[0], top, p0[2]}, {p1[0], top, p1[2]}};
                AddWallPolygon(piece.Triangles, quad, outward, p0, along, {30.76F, 0.0F, 40.55F, -23315.0F}, 130U);
            }
        }
    };
    wall(3150.0F, -2850.0F, 3150.0F, -330.0F);   // East
    wall(-1600.0F, -2850.0F, 3150.0F, -2850.0F); // North, on west behind the market's north end: no gap
                                                 // to the north-west past the precinct's corner
    wall(420.0F, -1950.0F, 420.0F, -2850.0F);    // West, north of the market
    // The south, past the railing, is only roof high: at 550 it would stand over the market's houses
    // like a slab on their roofs
    wall(600.0F, -20.0F, 3360.0F, -20.0F, 300.0F);   // From x 600: west of it are the market's houses by its stairs
    wall(3360.0F, -20.0F, 3360.0F, -330.0F, 300.0F);   // The south strip's east end
    list.push_back(std::move(piece));
}

// The Market's south-west corner house (by the back alley's mouth): its roof slopes east from the
// ridge (x -706, y 470) to x -539 (y 319), but its front walls go on to x -460, their top at y 296 -
// the front 80 has no roof, an open notch over two bare walls seen from the market. The slope is
// carried on from x -541 to the front wall's top at x -452 (y 290), z 180..474, both faces, in the
// roof's own tiles (its mapping: s 34.84 a unit along z from 22870 at z 185, a tile less; t 30.16 a
// unit down the slope from 1281 at x -580.8).
void AddCornerHouseRoof(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    TownPiece piece{scene, texture, count, {}, {}};
    piece.ShadeMatch = true;
    piece.ShadeFrom = {-706.5F, -538.5F, 310.0F, 480.0F, 180.0F, 475.0F};
    const auto corner = [&](float x, float z, bool up) {
        TownVertex v{};
        v.Position[0] = x, v.Position[2] = z;
        v.Position[1] = 321.0F + (x + 541.0F) * (290.0F - 321.0F) / (-452.0F + 541.0F);
        v.Normal[0] = static_cast<int8_t>(up ? 37 : -37), v.Normal[1] = static_cast<int8_t>(up ? 121 : -121);
        v.Colour[0] = v.Colour[1] = v.Colour[2] = 130U, v.Colour[3] = 255U;
        v.Uv[0] = ClampUv(22870.0F - 8192.0F + (z - 185.0F) * 34.84F);
        v.Uv[1] = ClampUv(1281.0F - 30.16F * (x + 580.8F));
        return v;
    };
    for (const bool up : {true, false}) {
        const TownVertex a = corner(-541.0F, 180.0F, up), b = corner(-452.0F, 180.0F, up), c = corner(-452.0F, 474.0F, up),
                         d = corner(-541.0F, 474.0F, up);
        if (up) {
            for (const auto &v : {a, c, b, a, d, c}) piece.Triangles.push_back(v);
        } else {
            for (const auto &v : {a, b, c, a, c, d}) piece.Triangles.push_back(v);
        }
    }
    list.push_back(std::move(piece));
}

// Link's house (scene 52) has no ceiling: its round wall (radius about 150) ends at y 128 with only a
// flat brim going outwards, the game's camera never looking up - in first person the scene's yellow
// backdrop shows overhead. A low cone of the wall's own planks from the wall's top to a crown 40 above
// the middle, drawn from both sides: s back and forth a quarter turn at a time (the texture's whole
// width), t back down the planks from the wall's top (200 a unit).
void AddHouseCeiling(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    TownPiece piece{scene, texture, count, {}, {}};
    piece.ShadeMatch = true;
    piece.ShadeFrom = {-160.0F, 160.0F, 90.0F, 130.0F, -160.0F, 160.0F};
    constexpr float kRim = 154.0F, kTop = 127.0F, kCrown = 167.0F, kPi = 3.14159265F;
    constexpr int kSides = 32;
    const auto corner = [&](float radius, int side) {
        const float angle = 2.0F * kPi * static_cast<float>(side) / static_cast<float>(kSides);
        TownVertex v{};
        v.Position[0] = radius * std::sin(angle), v.Position[2] = radius * std::cos(angle);
        v.Position[1] = kTop + (kCrown - kTop) * (1.0F - radius / kRim);
        v.Normal[1] = -127;
        v.Colour[0] = v.Colour[1] = v.Colour[2] = 110U, v.Colour[3] = 255U;
        const float quarter = static_cast<float>(side % (kSides / 2)) / static_cast<float>(kSides / 4);   // 0 .. 2
        v.Uv[0] = ClampUv(32767.0F * (quarter <= 1.0F ? quarter : 2.0F - quarter));
        v.Uv[1] = ClampUv(32767.0F - (kRim - radius) * 200.0F);
        return v;
    };
    for (int side = 0; side < kSides; ++side) {
        const TownVertex a = corner(kRim, side), b = corner(kRim, side + 1);
        TownVertex b2 = b;   // The turn's last side: its s from the far end, not the start
        if ((side + 1) % (kSides / 2) == 0) b2.Uv[0] = a.Uv[0] > 16000 ? 32767 : 0;
        TownVertex middle = corner(0.0F, side);
        middle.Uv[0] = static_cast<int16_t>((a.Uv[0] + b2.Uv[0]) / 2);
        for (const auto &v : {a, b2, middle, a, middle, b2}) piece.Triangles.push_back(v);
    }
    list.push_back(std::move(piece));
}

bool TownRebuildOn();
bool TownFilled() {
    static const bool on = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TOWN_FILLED");
        return value == nullptr || std::strcmp(value, "0") != 0;
    }();
    return on && TownRebuildOn();
}

// The Market's fountain: its white stone ledge (the base's top, y 13) runs out to r 118.7 and stops - no
// face under its edge, so in first person the ground shows through under it. Its edge is carried
// straight down to the ground and no further out, 32 sides as the ledge's own, in the ledge's stone
// (its texture's s 12464..16448 a side, t up from 14392), shaded as the ledge.
void AddFountainSkirt(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    TownPiece piece{scene, texture, count, {}, {}};
    piece.ShadeMatch = true;
    piece.ShadeFrom = {100.0F, 120.0F, 12.0F, 14.0F, -30.0F, 30.0F};
    constexpr int kSides = 32;
    constexpr float kRadius = 118.7F, kTop = 13.0F, kPi = 3.14159265F;
    const auto vertex = [](float x, float y, float z, float nx, float nz, float u, float v) {
        TownVertex t{};
        t.Position[0] = x, t.Position[1] = y, t.Position[2] = z;
        t.Normal[0] = static_cast<int8_t>(nx * 127.0F), t.Normal[2] = static_cast<int8_t>(nz * 127.0F);
        t.Colour[0] = t.Colour[1] = t.Colour[2] = 130U, t.Colour[3] = 255U;
        t.Uv[0] = ClampUv(u), t.Uv[1] = ClampUv(v);
        return t;
    };
    for (int i = 0; i < kSides; ++i) {
        const float a0 = 2.0F * kPi * i / kSides, a1 = 2.0F * kPi * (i + 1) / kSides, am = (a0 + a1) * 0.5F;
        const float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1), cm = std::cos(am), sm = std::sin(am);
        const TownVertex p0 = vertex(kRadius * c0, -1.0F, kRadius * s0, cm, sm, 12464.0F, 14392.0F);
        const TownVertex p1 = vertex(kRadius * c1, -1.0F, kRadius * s1, cm, sm, 16448.0F, 14392.0F);
        const TownVertex p2 = vertex(kRadius * c1, kTop, kRadius * s1, cm, sm, 16448.0F, 16400.0F);
        const TownVertex p3 = vertex(kRadius * c0, kTop, kRadius * s0, cm, sm, 12464.0F, 16400.0F);
        for (const auto *v : {&p0, &p1, &p2, &p0, &p2, &p3}) piece.Triangles.push_back(*v);   // Facing out, as the ring was
    }
    list.push_back(std::move(piece));
}

// The pot shop on the Market's square (its front at x 520, z -283..27): only its front and its south
// side are built - the north one, along the Temple road, is open. Its south side (x 515..795,
// z 20..45) mirrored about the shop's middle onto the north (z -283).
void AddPotShopSide(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    TownPiece piece{scene, texture, count, {}, {}};
    TownCopy copy{};
    copy.Box = {512.0F, 800.0F, -1.0F, 170.0F, 20.0F, 46.0F};
    copy.Source = {{520.0F, 0.0F, 27.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    copy.Target = {{520.0F, 0.0F, -283.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F}};
    copy.BothSides = true;
    piece.Copies.push_back(copy);
    list.push_back(std::move(piece));
}

// The Happy Mask Shop (the Market's tent by the Temple road, x 195..495, z -690..-480): built only as its
// camera sees it, from the square - from the Temple's side, its back, there is no geometry. Each of its
// draws given its twin, turned half round about its middle (x 345, z -585): its front and side become
// its back and other side.
void AddMaskShopBack(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    TownPiece piece{scene, texture, count, {}, {}};
    TownCopy copy{};
    copy.Box = {195.0F, 495.0F, -1.0F, 400.0F, -690.0F, -480.0F};
    copy.Exclude = {195.0F, 495.0F, -1.0F, 0.6F, -690.0F, -480.0F};   // Not the paving
    copy.Source = copy.Target = {{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    copy.TwinOnly = true;
    copy.TwinX = 345.0F, copy.TwinZ = -585.0F;
    piece.Copies.push_back(copy);
    list.push_back(std::move(piece));
}

// The Temple road's last paving, its north half (x 885..1002, z -687..-569), one tile on to the steps
// (x 1002..1119): under the flower bed taken out there is only the Temple's own bare earth, lower, so
// the square is tiled like the path round it
void AddRoadEndPaving(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    TownPiece piece{scene, texture, count, {}, {}};
    TownCopy copy{};
    copy.Box = {880.0F, 1006.0F, -1.0F, 1.0F, -690.0F, -565.0F};
    copy.Source = {{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    copy.Target = {{117.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    piece.Copies.push_back(copy);
    list.push_back(std::move(piece));
}

// The railing on the Temple steps' south retaining wall (z -316, Temple frame): its west panel runs from x 617
// to 297, but the wall under it starts at x 420 - it stands out over the air. That panel taken out
// (TownDrops) and made again from x 617 to 420, its texture as it was (the bars as wide).
void AddRailingEnd(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    TownPiece piece{scene, texture, count, {}, {}};
    piece.ShadeMatch = true;
    piece.ShadeFrom = {620.0F, 940.0F, 65.0F, 155.0F, -320.0F, -312.0F};
    const auto vertex = [](float x, float y, float u, float v) {
        TownVertex t{};
        t.Position[0] = x, t.Position[1] = y, t.Position[2] = -316.2F;
        t.Normal[2] = -127;
        t.Colour[0] = t.Colour[1] = t.Colour[2] = 130U, t.Colour[3] = 255U;
        t.Uv[0] = ClampUv(u), t.Uv[1] = ClampUv(v);
        return t;
    };
    constexpr float kCut = 420.0F, kS = 128.0F + (617.2F - kCut) / 320.0F * (24543.0F - 128.0F);
    const TownVertex a = vertex(617.2F, 150.0F, 128.0F, 8095.0F), b = vertex(617.2F, 70.0F, 128.0F, 128.0F);
    const TownVertex c = vertex(kCut, 150.0F, kS, 8095.0F), d = vertex(kCut, 70.0F, kS, 128.0F);
    for (const auto *v : {&a, &b, &c, &c, &b, &d}) piece.Triangles.push_back(*v);
    list.push_back(std::move(piece));
}

// The flower bed along the Temple square's west edge (x 600..662, z -1475..-723, Temple frame): its brick border
// is built only on its west side (the Market's), its flowers on bare grass from the square. That side turned
// half round about the bed's middle: its east side.
void AddPrecinctBedSide(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count) {
    TownPiece piece{scene, texture, count, {}, {}};
    TownCopy copy{};
    copy.Box = {595.0F, 614.0F, -6.0F, 74.0F, -1480.0F, -700.0F};
    copy.Source = copy.Target = {{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    copy.TwinOnly = true;
    copy.TwinX = 631.0F, copy.TwinZ = -1099.0F;
    piece.Copies.push_back(copy);
    list.push_back(std::move(piece));
}

// The Temple road's north side, from the Happy Mask Shop to the steps: the south side's brick retaining wall
// with its iron railing, as that side (its brick: s 60.36 a unit, t up 43..2567, its top 2567..2952; the
// railing as AddRailingEnd's), the road's own low wall behind it. Temple frame: its face at z -427.5 (the
// Market's -558), x -40..600.
[[maybe_unused]] void AddNorthRoadWall(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count, bool railing) {
    TownPiece piece{scene, texture, count, {}, {}};
    piece.ShadeMatch = true;
    piece.ShadeFrom = railing ? std::array<float, 6>{620.0F, 940.0F, 65.0F, 155.0F, -320.0F, -312.0F}
                              : std::array<float, 6>{420.0F, 780.0F, -5.0F, 71.0F, -322.0F, -308.0F};
    constexpr float kFace = -427.5F, kBack = -479.5F, kRail = -431.5F;
    const auto vertex = [](float x, float y, float z, int nz, float u, float v) {
        TownVertex t{};
        t.Position[0] = x, t.Position[1] = y, t.Position[2] = z;
        t.Normal[1] = static_cast<int8_t>(nz == 0 ? 127 : 0), t.Normal[2] = static_cast<int8_t>(nz);
        t.Colour[0] = t.Colour[1] = t.Colour[2] = 130U, t.Colour[3] = 255U;
        t.Uv[0] = ClampUv(u), t.Uv[1] = ClampUv(v);
        return t;
    };
    const auto both = [&](const TownVertex &a, const TownVertex &b, const TownVertex &c, const TownVertex &d) {
        for (const auto *v : {&a, &b, &c, &a, &c, &d, &a, &c, &b, &a, &d, &c}) piece.Triangles.push_back(*v);
    };
    for (const float x0 : {-40.0F, 280.0F}) {
        const float x1 = x0 + 320.0F;
        if (railing) {
            both(vertex(x1, 70.0F, kRail, 127, 128.0F, 128.0F), vertex(x0, 70.0F, kRail, 127, 24543.0F, 128.0F),
                 vertex(x0, 150.0F, kRail, 127, 24543.0F, 8095.0F), vertex(x1, 150.0F, kRail, 127, 128.0F, 8095.0F));
        } else {
            const float s0 = 86.0F, s1 = 86.0F + 320.0F * 60.36F;
            both(vertex(x1, -4.0F, kFace, 127, s0, 43.0F), vertex(x0, -4.0F, kFace, 127, s1, 43.0F),
                 vertex(x0, 70.0F, kFace, 127, s1, 2567.0F), vertex(x1, 70.0F, kFace, 127, s0, 2567.0F));
            both(vertex(x1, 70.0F, kFace, 0, s0, 2567.0F), vertex(x0, 70.0F, kFace, 0, s1, 2567.0F),
                 vertex(x0, 70.0F, kBack, 0, s1, 2952.0F), vertex(x1, 70.0F, kBack, 0, s0, 2952.0F));
            both(vertex(x1, -4.0F, kBack, -127, s0, 43.0F), vertex(x0, -4.0F, kBack, -127, s1, 43.0F),
                 vertex(x0, 70.0F, kBack, -127, s1, 2567.0F), vertex(x1, 70.0F, kBack, -127, s0, 2567.0F));
        }
    }
    if (!railing)   // Its end at the shop, closed
        both(vertex(-40.0F, -4.0F, kFace, 0, 86.0F, 43.0F), vertex(-40.0F, -4.0F, kBack, 0, 3225.0F, 43.0F),
             vertex(-40.0F, 70.0F, kBack, 0, 3225.0F, 2567.0F), vertex(-40.0F, 70.0F, kFace, 0, 86.0F, 2567.0F));
    list.push_back(std::move(piece));
}

// The fountain's basin under its water: the square's paving and a square decal (x -65..65) show through the
// water. A disc just under it (y 1.5, r 106: inside the basin's wall), in the basin's own stone - only the
// water and an even floor seen in the basin. Always (not only with the first-person town).
void AddFountainFill(std::vector<TownPiece> &list, int scene, uint64_t texture, uint32_t count, bool night) {
    TownPiece piece{scene, texture, count, {}, {}};
    // The basin's own stone, shaded as its sloping inside: clear water over an even floor (a deep blue
    // disc hides the water's transparency)
    piece.ShadeMatch = true;
    piece.ShadeFrom = {80.0F, 112.0F, 0.5F, 9.0F, -60.0F, 60.0F};
    (void)night;
    constexpr int kSides = 32;
    constexpr float kRadius = 106.0F, kY = 1.5F, kPi = 3.14159265F;
    const uint8_t colour[3] = {130U, 130U, 130U};
    const auto vertex = [&](float x, float z) {
        TownVertex t{};
        t.Position[0] = x, t.Position[1] = kY, t.Position[2] = z;
        t.Normal[1] = 127;
        for (int c = 0; c < 3; ++c) t.Colour[c] = colour[c];
        t.Colour[3] = 255U;
        t.Uv[0] = ClampUv(12464.0F + (x / kRadius + 1.0F) * 1990.0F), t.Uv[1] = ClampUv(14392.0F + (z / kRadius + 1.0F) * 1990.0F);
        return t;
    };
    const TownVertex middle = vertex(0.0F, 0.0F);
    for (int i = 0; i < kSides; ++i) {
        const float a0 = 2.0F * kPi * i / kSides, a1 = 2.0F * kPi * (i + 1) / kSides;
        const TownVertex p0 = vertex(kRadius * std::cos(a0), kRadius * std::sin(a0)), p1 = vertex(kRadius * std::cos(a1), kRadius * std::sin(a1));
        for (const auto *v : {&middle, &p1, &p0, &middle, &p0, &p1}) piece.Triangles.push_back(*v);   // Both faces
    }
    list.push_back(std::move(piece));
}

constexpr uint64_t kMarketWater = 0x9EB9FD2811911AEFULL;

// ... and its water blue (the game's is a green teal): its vertex colours tinted, the same sheet
void TintFountainWater(Oot3dPicaVulkanDrawPlan &plan, int scene) {
    if ((scene != 32 && scene != 33) || plan.Textures.empty() ||
        plan.Textures.front().NativeContentHash != kMarketWater || (plan.VertexCount != 192U && plan.VertexCount != 240U))
        return;
    // Keep the animated sheet and native lighting, without the paving visible below.
    plan.State.OutputMerger.Blend.Enabled = false;
    for (const auto &attribute : plan.VertexAttributes) {
        if (attribute.Location != 2U || attribute.ComponentCount != 4U ||
            attribute.Format != Oot3dNativeGame::Oot3dPicaVertexFormat::UnsignedByte)
            continue;
        for (auto &binding : plan.VertexBindings) {
            if (binding.Binding != attribute.Binding || binding.InputRate != Oot3dNativeGame::Oot3dPicaVertexInputRate::PerVertex ||
                binding.ByteStride == 0U)
                continue;
            auto &bytes = binding.MutableBytes();
            constexpr float kTint[3] = {0.45F, 0.78F, 1.35F};
            for (size_t at = attribute.ByteOffset; at + 3U <= bytes.size(); at += binding.ByteStride)
                for (int c = 0; c < 3; ++c)
                    bytes[at + static_cast<size_t>(c)] =
                        static_cast<uint8_t>(std::clamp(std::lround(bytes[at + static_cast<size_t>(c)] * kTint[c]), 0L, 255L));
        }
    }
}

// The lace and glass in the Back Alley house are separate draws. Reuse the
// other table's four feet and column, leaving its draped edge and setting alone.
void AddParlourTable(std::vector<TownPiece> &list) {
    TownPiece table{53, 0x2406041C3F737AC9ULL, 576U, {}, {}};
    TownCopy base{};
    base.Box = {-187.0F, -134.0F, -1.0F, 37.0F, -54.0F, 3.0F};
    base.Exclude = {-187.0F, -134.0F, 30.0F, 37.0F, -54.0F, 3.0F};
    base.Source = {{-161.489F, 0.0F, -25.321F}, {1, 0, 0}, {0, 0, 1}};
    base.Target = {{-1.108F, 0.0F, 0.0F}, {1, 0, 0}, {0, 0, 1}};
    table.Copies.push_back(base);

    // A closed wooden top just inside the 32-sided lace perimeter (y 36.386).
    constexpr int sides = 32;
    const auto vertex = [](int i, float y, int face) {
        const float angle = static_cast<float>(i % sides) * (6.28318531F / sides);
        const float x = std::cos(angle), z = std::sin(angle);
        TownVertex v{};
        const float radius = i < 0 ? 0.0F : 33.4F;
        v.Position[0] = -1.108F + radius * x;
        v.Position[1] = y;
        v.Position[2] = radius * z;
        if (face == 0) {
            v.Normal[0] = static_cast<int8_t>(127.0F * x);
            v.Normal[2] = static_cast<int8_t>(127.0F * z);
        } else {
            v.Normal[1] = static_cast<int8_t>(127 * face);
        }
        v.Colour[0] = 220U;
        v.Colour[1] = 172U;
        v.Colour[2] = 95U;
        v.Colour[3] = 255U;
        v.Uv[0] = ClampUv(22528.0F + (face == 0 ? (y - 34.3F) * 850.0F : radius * x * 49.0F));
        v.Uv[1] = ClampUv(20480.0F + (face == 0 ? (i % 2 == 0 ? -9600.0F : 9600.0F) : radius * z * 300.0F));
        return v;
    };
    constexpr float top = 36.29F, bottom = 32.4F;
    for (int i = 0; i < sides; ++i) {
        const int j = i + 1;
        const auto a = vertex(i, bottom, 0), b = vertex(i, top, 0);
        const auto c = vertex(j, top, 0), e = vertex(j, bottom, 0);
        table.Triangles.insert(table.Triangles.end(),
                               {a, b, c, a, c, e, vertex(-1, top, 1), vertex(j, top, 1), vertex(i, top, 1),
                                vertex(-1, bottom, -1), vertex(i, bottom, -1), vertex(j, bottom, -1)});
    }
    list.push_back(std::move(table));
}

// Impa's house. Keep the room's own texture atlas and vertex lighting.
void AddImpaHouse(std::vector<TownPiece> &list) {
    TownPiece props{55, 0x6931EA11957E6EC9ULL, 5253U, {}, {}};
    constexpr WallFrame frame{{0, 0, 0}, {1, 0, 0}, {0, 0, 1}};
    // Each hexagonal ring lacks one rear panel. Rotate only the opposite
    // panel, keeping the complete shoulder and lip untouched.
    const auto panel = [&](std::array<float, 6> box) {
        TownCopy copy{};
        copy.Box = box;
        copy.Source = copy.Target = frame;
        copy.TwinOnly = true;
        copy.TwinX = -10.4024F;
        copy.TwinZ = -216.3188F;
        props.Copies.push_back(copy);
    };
    panel({-11.3F, -8.4F, 119.9F, 134.5F, -214.3F, -213.5F});
    panel({-10.8F, -9.6F, 136.9F, 145.1F, -215.6F, -215.2F});

    // The stall was built for the view from the door. Give both runs,
    // including the little side gate, a reverse face. The front uprights
    // are half diamonds, so reflect them to complete their cross section.
    const auto back = [&](std::array<float, 6> box, bool upright) {
        TownCopy copy{};
        copy.Box = box;
        copy.Source = copy.Target = frame;
        if (upright) {
            copy.Source.Origin[2] = copy.Target.Origin[2] = -160.0F;
            copy.Target.Outward[2] = -1.0F;
        } else {
            copy.BothSides = copy.SkipOriginal = true;
        }
        props.Copies.push_back(copy);
    };
    back({36, 44, -1, 85, -301, -156}, false);
    back({43, 179, 6, 79, -160, -158.5F}, true);
    back({43, 179, 0, 85, -158.1F, -157.9F}, false);

    // The three pools of wax and the candle on the downstairs table were
    // suspended above the cloth (y 26.324). Seat the stem in the centre pool.
    const auto lower = [&](TownPiece &piece, std::array<float, 6> box, float drop) {
        TownCopy copy{};
        copy.Box = box;
        copy.Source = copy.Target = frame;
        copy.Target.Origin[1] = -drop;
        piece.Hide.push_back(box);
        piece.Copies.push_back(copy);
    };
    lower(props, {-7, 7, 31, 33, -14, 14}, 5.42F);
    lower(props, {-2, 2, 33, 43, -2, 2}, 5.82F);
    TownPiece glow{55, 0x129E0ED4EF588A71ULL, 276U, {}, {}};
    lower(glow, {-18, 18, 43, 44, -18, 18}, 5.82F);
    list.push_back(std::move(glow));
    list.push_back(std::move(props));
}

const std::vector<TownPiece> &TownPieces() {
    static const std::vector<TownPiece> pieces = [] {
        std::vector<TownPiece> list;
        AddParlourTable(list);
        AddImpaHouse(list);
        AddHouseCeiling(list, 52, 0xAE546CAF863E91C7ULL, 423U);
        AddFountainFill(list, 32, 0xFBC5F2D040F5046FULL, 2862U, false);
        AddFountainFill(list, 33, 0x4A78BDCCC62F17C5ULL, 2850U, true);
        if (!std::getenv("TRIAEVUM_VR_TOWN_DUMP")) {
            list.push_back(TownPiece{32, kMarketWater, 192U, {}, {}});
            list.push_back(TownPiece{33, kMarketWater, 192U, {}, {}});
        }
        // The rest: the first-person town's - vr.cfg first_person_town
        if (!TownRebuildOn()) return list;
        if (TownFilled()) {
            AddFountainSkirt(list, 32, 0xFBC5F2D040F5046FULL, 2862U);
            AddFountainSkirt(list, 33, 0x4A78BDCCC62F17C5ULL, 2850U);
            AddPotShopSide(list, 32, 0x7BF21BD705A8F901ULL, 858U);
            AddRoadEndPaving(list, 32, 0xF4AA8AC54696524EULL, 1089U);
            AddRoadEndPaving(list, 33, 0xF4AA8AC54696524EULL, 1089U);
            AddRoadEndPaving(list, 34, 0x41219AFB9D7AAEBEULL, 984U);
            AddRailingEnd(list, 35, 0x534E301E9369DFAFULL, 108U);
            AddRailingEnd(list, 36, 0x534E301E9369DFAFULL, 108U);
            AddRailingEnd(list, 37, 0x4260C0F18E4364A7ULL, 102U);
            AddPrecinctBedSide(list, 35, 0xC156010DD197645BULL, 1284U);
            AddPrecinctBedSide(list, 36, 0xC156010DD197645BULL, 1284U);
            AddPrecinctBedSide(list, 37, 0x2A7E33C79741ABDAULL, 1182U);
            // The road's north side, the Mask Shop to the steps, is left open (AddNorthRoadWall is not called)
            for (const auto &[texture, count] : std::initializer_list<std::pair<uint64_t, uint32_t>>{
                     {0xA1E0704F1E9772A8ULL, 258U}, {0xE42A7C2920066C74ULL, 3864U}, {0xCC258D386555C66DULL, 627U},
                     {0x1F538A9700B67957ULL, 540U}, {0x4C07E370866ED589ULL, 324U}, {0xABDC96A7600E1367ULL, 162U},
                     {0xBF205015CE80FDCDULL, 774U}, {0xBCF12A3888AE4118ULL, 168U}})
                AddMaskShopBack(list, 32, texture, count);
            // By night: its own draws, less the window glows
            for (const auto &[texture, count] : std::initializer_list<std::pair<uint64_t, uint32_t>>{
                     {0xC5A1393D2619F05DULL, 162U}, {0x1BC2008496701A1EULL, 3897U}, {0xB2D4AA67E5F1F4DCULL, 627U},
                     {0x15FF2D4A7013CE9FULL, 564U}, {0xABB55BC5684443D7ULL, 345U}, {0xABDC96A7600E1367ULL, 174U},
                     {0x5B2881426C6BA39BULL, 816U}, {0x48AB21353986E1F6ULL, 168U}, {0x042B70C1ECAC5803ULL, 168U},
                     {0xF9B80AB4B0CD4E83ULL, 2136U}})
                AddMaskShopBack(list, 33, texture, count);
            AddPotShopSide(list, 33, 0x06EF63906F12BEDEULL, 888U);
            AddPotShopSide(list, 34, 0xA42B23818D3E026CULL, 954U);
        }
        // The Market's corner house by the alley's mouth: its front roofed (by day, by night)
        AddCornerHouseRoof(list, 32, 0x4C07E370866ED589ULL, 324U);
        AddCornerHouseRoof(list, 33, 0xABB55BC5684443D7ULL, 345U);
        constexpr float kHigh = 1.0e9F;
        // The market's flower beds: by day (32) and by night (33) - the ruined market has none
        AddMarketBeds(list, 32, 0xFBC5F2D040F5046FULL, 2862U);
        AddMarketBeds(list, 33, 0x4A78BDCCC62F17C5ULL, 2850U);
        // The Market Entrance's west yard closed by the town wall: 27, 28 (the wall's draw its own count
        // there), the ruined 29
        AddEntranceTownWall(list, 27, 0xC0FC00E170479C5CULL, 192U, 120U);
        AddEntranceTownWall(list, 28, 0xC0FC00E170479C5CULL, 252U, 120U);
        AddEntranceTownWall(list, 29, 0xC9A67E864FA73B24ULL, 192U, 120U);
        // The Market Entrance's flower beds: the child's by day (27) and night (28), the ruined (29)
        AddEntranceBeds(list, 27, 0x48E04AD62DBBF53FULL, 174U);
        AddEntranceBeds(list, 28, 0x48E04AD62DBBF53FULL, 174U);
        AddEntranceBeds(list, 29, 0x0F3BA58D93189114ULL, 339U);
        // The Temple of Time's doorway: its passage ends at a dark wall (x 1760, y 110..421) - left out, so
        // the temple's hall (a backdrop) shows through it; by day (35), by night (36), ruined (37)
        AddTempleDoorFill(list, 35, 0x5C56B1B36559200BULL, 2211U);
        AddTempleDoorFill(list, 36, 0x5C56B1B36559200BULL, 2211U);
        AddTempleDoorFill(list, 37, 0x5C40494FD8FDF41EULL, 1773U);
        // ... its precinct walled round (by day, by night, ruined)
        AddTemplePrecinctWalls(list, 35, 0x5C56B1B36559200BULL, 2211U);
        AddTemplePrecinctWalls(list, 36, 0x5C56B1B36559200BULL, 2211U);
        AddTemplePrecinctWalls(list, 37, 0x5C40494FD8FDF41EULL, 1773U);
        const std::array<float, 6> passageEnd{1755.0F, 1765.0F, 105.0F, 425.0F, -1270.0F, -1090.0F};
        list.push_back({35, 0x40483425F71A4123ULL, 930U, {}, {}, {passageEnd}});
        list.push_back({36, 0x40483425F71A4123ULL, 924U, {}, {}, {passageEnd}});
        list.push_back({37, 0x5F3722FDA6904F32ULL, 876U, {}, {}, {passageEnd}});
        // The back alley's thin barrels: by day (30) and by night (31) in their props' draws
        AddAlleyBarrels(list, 30, 0x49F462754B76924DULL, 2937U);
        AddAlleyBarrels(list, 31, 0x49F462754B76924DULL, 2841U);
        // The back alley by day (scene 30)
        AddAlley(list, {30,
                        {{0x5296406B361D9E4DULL, 72U},      // the doorway's frame
                         {0x191ADE94AF47D0CAULL, 1251U},    // the atlas: planter
                         {0x191ADE94AF47D0CAULL, 1251U},    // ... and lantern
                         {0x49F462754B76924DULL, 2937U},    // barrels and crates
                         {0xB762B979A9F87419ULL, 5463U},    // flowers, greenery
                         {0x5B2881426C6BA39BULL, 1008U},    // shuttered windows
                         {0xBA2750B66B57F543ULL, 1647U},    // shadows
                         {0x1BC2008496701A1EULL, 3072U}},   // beams
                        {0xABB55BC5684443D7ULL, 60U}, {0xF4AA8AC54696524EULL, 432U},
                        {0x06EF63906F12BEDEULL, 846U}, {0xB2D4AA67E5F1F4DCULL, 291U},
                        {{0x1BC2008496701A1EULL, 3072U},    // beams (the plaster: each front's own panels)
                         {0x48AB21353986E1F6ULL, 126U},     // barred windows
                         {0x191ADE94AF47D0CAULL, 1251U},    // sills
                         {0xBA2750B66B57F543ULL, 1647U}}}); // shadows (translucent)
        // ... and by night (scene 31): the same places in its own draws (their counts its own), its
        // lantern lit, in a draw of its own
        AddAlley(list, {31,
                        {{0x5296406B361D9E4DULL, 72U},      // the doorway's frame
                         {0x191ADE94AF47D0CAULL, 1146U},    // the atlas: planter
                         {0xE5CAF0F0EDA3F9F4ULL, 201U},     // the lit lantern
                         {0x49F462754B76924DULL, 2841U},    // barrels and crates
                         {0xB762B979A9F87419ULL, 5463U},    // flowers, greenery
                         {0x5B2881426C6BA39BULL, 1038U},    // shuttered windows
                         {0xBA2750B66B57F543ULL, 1311U},    // shadows
                         {0x1BC2008496701A1EULL, 3201U}},   // beams
                        {0xABB55BC5684443D7ULL, 60U}, {0xF4AA8AC54696524EULL, 750U},
                        {0x06EF63906F12BEDEULL, 891U}, {0xB2D4AA67E5F1F4DCULL, 342U},
                        {{0x1BC2008496701A1EULL, 3201U},    // beams
                         {0x48AB21353986E1F6ULL, 126U},     // barred windows
                         {0x191ADE94AF47D0CAULL, 1146U},    // sills
                         {0xBA2750B66B57F543ULL, 1311U}},   // shadows (translucent)
                        0.55F});                           // Made pieces dimmed for the night
        // The ruined Market Entrance (scene 29): one plaster draw to the ridge (53 s a unit along,
        // 62 t a unit up from 64 at the ground)
        AddEntranceHouses(list, {29, 0xA8891463F5ADBB49ULL, 60U, {53.0F, 64.0F, 62.0F, 64.0F}, kHigh, 0U, 0U, {},
                                 0x0FCA1316CEC11C4DULL, 48U, -593.0F, -188.1F, 150U,
                                 {{0x1F6EC934CA81469BULL, 264U, true, false},     // the beams
                                  {0xE3CA30AFA8F6BD03ULL, 216U, false, true},     // window frames, shutters
                                  {0xBA2750B66B57F543ULL, 264U, false, true}}});  // their shadows (translucent)
        // The Market Entrance by day, as a child (scene 27): its plaster in two draws, to y 393.6 (no
        // normal of its own: the draw's) and the gable above; flower boxes and ivy at the windows
        AddEntranceHouses(list, {27, 0x06EF63906F12BEDEULL, 36U, {71.62F, 86.0F, 82.45F, 200.0F}, 393.6F,
                                 0xB2D4AA67E5F1F4DCULL, 24U, {53.26F, 123.0F, 59.85F, 790.0F},
                                 0xABB55BC5684443D7ULL, 48U, -593.7F, -188.8F, 170U,
                                 {{0x1BC2008496701A1EULL, 264U, true, false},     // the beams
                                  {0x5B2881426C6BA39BULL, 216U, false, true},     // window frames, shutters
                                  {0xBA2750B66B57F543ULL, 450U, false, true},     // their shadows (translucent)
                                  {0xB2F039B81867D568ULL, 2082U, false, true}}}); // flower boxes, ivy
        // ... and by night (scene 28): its flowers' own texture, the windows' glow (lit panes), its
        // lone roof's draw a little larger
        AddEntranceHouses(list, {28, 0x06EF63906F12BEDEULL, 36U, {71.62F, 86.0F, 82.45F, 200.0F}, 393.6F,
                                 0xB2D4AA67E5F1F4DCULL, 24U, {53.26F, 123.0F, 59.85F, 790.0F},
                                 0xABB55BC5684443D7ULL, 54U, -592.8F, -187.9F, 170U,
                                 {{0x1BC2008496701A1EULL, 264U, true, false},     // the beams
                                  {0x5B2881426C6BA39BULL, 216U, false, true},     // window frames, shutters
                                  {0xBA2750B66B57F543ULL, 450U, false, true},     // their shadows (translucent)
                                  {0xB762B979A9F87419ULL, 2082U, false, true},    // flower boxes, ivy
                                  {0x56B840A550B62E97ULL, 12U, false, true}}});   // the windows' glow
        return list;
    }();
    return pieces;
}

// The town's layout of a room mesh: v0 f32 x3, v1 s8 x3, v2 u8 x4, v3 s16 x2, each in a binding
// of its own with that stride; the binding of each, or false. The normal and the colour may instead be the
// draw's own (a per-instance value, as the child Market Entrance's lower plaster): no binding then.
bool TownLayout(const Oot3dPicaVulkanDrawPlan &plan, Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *(&bindings)[4],
                Oot3dPicaVulkanDrawPlan &mutablePlan) {
    struct Expected {
        uint8_t Location;
        Oot3dPicaVertexFormat Format;
        uint8_t Components;
        uint16_t Stride;
    };
    static constexpr Expected kExpected[4] = {{0, Oot3dPicaVertexFormat::Float, 3, 12},
                                              {1, Oot3dPicaVertexFormat::SignedByte, 3, 3},
                                              {2, Oot3dPicaVertexFormat::UnsignedByte, 4, 4},
                                              {3, Oot3dPicaVertexFormat::SignedShort, 2, 4}};
    for (int i = 0; i < 4; ++i) {
        bindings[i] = nullptr;
        bool drawsOwn = false;   // The normal: the draw's one, per instance
        for (const auto &a : plan.VertexAttributes) {
            if (a.Location != kExpected[i].Location) continue;
            for (const auto &b : plan.VertexBindings)
                if ((i == 1 || i == 2) && b.Binding == a.Binding &&
                    b.InputRate == Oot3dNativeGame::Oot3dPicaVertexInputRate::PerInstance)
                    drawsOwn = true;
            if (drawsOwn) continue;
            if (a.Format != kExpected[i].Format || a.ComponentCount != kExpected[i].Components || a.ByteOffset != 0U)
                return false;
            for (auto &b : mutablePlan.VertexBindings)
                if (b.Binding == a.Binding && b.ByteStride == kExpected[i].Stride &&
                    b.InputRate == Oot3dNativeGame::Oot3dPicaVertexInputRate::PerVertex)
                    bindings[i] = &b;
        }
        if (bindings[i] == nullptr && !drawsOwn) return false;
    }
    return true;
}

// The draw's own vertex at a buffer position, as a TownVertex
TownVertex ReadTownVertex(Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *const (&bindings)[4], size_t at) {
    TownVertex v{};
    std::memcpy(v.Position, bindings[0]->ResolvedBytes().data() + at * 12U, 12U);
    if (bindings[1] != nullptr) std::memcpy(v.Normal, bindings[1]->ResolvedBytes().data() + at * 3U, 3U);
    if (bindings[2] != nullptr) std::memcpy(v.Colour, bindings[2]->ResolvedBytes().data() + at * 4U, 4U);
    std::memcpy(v.Uv, bindings[3]->ResolvedBytes().data() + at * 4U, 4U);
    return v;
}

// A source-space vertex moved onto the copy's wall
TownVertex MoveVertex(const TownVertex &v, const TownCopy &copy) {
    TownVertex moved = v;
    const Vec p = MoveToWall({v.Position[0], v.Position[1], v.Position[2]}, copy, false);
    const Vec n = MoveToWall({static_cast<float>(v.Normal[0]), static_cast<float>(v.Normal[1]),
                              static_cast<float>(v.Normal[2])},
                             copy, true);
    for (int i = 0; i < 3; ++i) {
        moved.Position[i] = p[i];
        moved.Normal[i] = static_cast<int8_t>(std::clamp(std::lround(n[i]), -127L, 127L));
    }
    return moved;
}

// The triangles a piece adds to this draw: its own, and its copies of the draw's triangles (read
// from the draw as the game gave it)
std::vector<TownVertex> PieceTriangles(const TownPiece &piece, const Oot3dPicaVulkanDrawPlan &plan,
                                       Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *const (&bindings)[4],
                                       size_t existing) {
    std::vector<TownVertex> out = piece.Triangles;
    // The original Market water stops 27 units from the centre. Close the
    // opening in the same draw. Both sheets use the same 16-sided inner
    // rim. Copy its exact positions, shading and UVs, including its seams.
    if (piece.TextureHash == kMarketWater && existing == 48U) {
        constexpr uint8_t rim[] = {33, 47, 46, 45, 44, 43, 42, 41, 40, 39, 38, 37, 36, 35, 34, 32};
        TownVertex centre = ReadTownVertex(bindings, rim[0]);
        centre.Position[0] = centre.Position[2] = 0.0F;
        centre.Uv[0] = 16384;
        centre.Uv[1] = 32767;
        for (size_t i = 0; i < std::size(rim); ++i) {
            out.push_back(centre);
            out.push_back(ReadTownVertex(bindings, rim[i]));
            out.push_back(ReadTownVertex(bindings, rim[(i + 1U) % std::size(rim)]));
        }
    }
    const auto indices = plan.ResolvedIndexBytes();
    const auto inside = [](const std::array<float, 6> &box, const float p[3]) {
        return box[0] <= box[1] && p[0] >= box[0] && p[0] <= box[1] && p[1] >= box[2] && p[1] <= box[3] &&
               p[2] >= box[4] && p[2] <= box[5];
    };
    for (const auto &copy : piece.Copies) {
        // A copy between frames of opposite hand is a mirror image: its triangles' corners reversed so
        // they still face out
        const auto hand = [](const WallFrame &f) {
            const Vec up{0, 1, 0};
            const Vec cross{up[1] * f.Outward[2] - up[2] * f.Outward[1], up[2] * f.Outward[0] - up[0] * f.Outward[2],
                            up[0] * f.Outward[1] - up[1] * f.Outward[0]};
            return Dot(f.Along, cross);
        };
        const bool mirrored = hand(copy.Source) * hand(copy.Target) < 0.0F;
        std::vector<std::array<TownVertex, 3>> selected;
        for (size_t i = 0; i + 6U <= indices.size() && i / 2U + 3U <= plan.VertexCount; i += 6U) {
            uint16_t t[3];
            std::memcpy(t, indices.data() + i, sizeof(t));
            std::array<TownVertex, 3> v{};
            bool ok = true;
            for (int k = 0; k < 3 && ok; ++k) {
                const int64_t at = static_cast<int64_t>(t[k]) + plan.BaseVertex;
                ok = at >= 0 && static_cast<size_t>(at) < existing;
                if (ok) v[k] = ReadTownVertex(bindings, static_cast<size_t>(at));
                ok = ok && inside(copy.Box, v[k].Position);
            }
            if (!ok) continue;
            const float centre[3] = {(v[0].Position[0] + v[1].Position[0] + v[2].Position[0]) / 3.0F,
                                     (v[0].Position[1] + v[1].Position[1] + v[2].Position[1]) / 3.0F,
                                     (v[0].Position[2] + v[1].Position[2] + v[2].Position[2]) / 3.0F};
            if (inside(copy.Exclude, centre) || inside(copy.Exclude2, centre)) continue;
            selected.push_back(v);
        }
        // The twin (Twin): the prop turned half round about a vertical axis through its middle (its
        // corners' extent's centre in x and z) - a box's or a squared prism's built front and side
        // become its missing back and other side, its faces still facing out
        float px = 0.0F, pz = 0.0F;
        const bool twinned = copy.Twin || copy.TwinOnly;
        if (twinned && !selected.empty()) {
            float lowX = std::numeric_limits<float>::infinity(), highX = -lowX, lowZ = lowX, highZ = -lowX;
            for (const auto &v : selected)
                for (const auto &c : v) {
                    lowX = std::min(lowX, c.Position[0]), highX = std::max(highX, c.Position[0]);
                    lowZ = std::min(lowZ, c.Position[2]), highZ = std::max(highZ, c.Position[2]);
                }
            px = (lowX + highX) * 0.5F, pz = (lowZ + highZ) * 0.5F;
            if (!std::isnan(copy.TwinX)) px = copy.TwinX, pz = copy.TwinZ;   // As given: its own footprint's
        }
        const auto twin = [&](TownVertex c) {
            c.Position[0] = 2.0F * px - c.Position[0], c.Position[2] = 2.0F * pz - c.Position[2];
            c.Normal[0] = static_cast<int8_t>(-std::max<int>(c.Normal[0], -127));
            c.Normal[2] = static_cast<int8_t>(-std::max<int>(c.Normal[2], -127));
            return c;
        };
        for (auto v : selected) {
            if (mirrored) std::swap(v[1], v[2]);
            if (!copy.TwinOnly && !copy.SkipOriginal)
                for (const auto &vertex : v) out.push_back(MoveVertex(vertex, copy));
            if (copy.BothSides)   // Its back: the corners reversed, the normal turned
                for (int k : {0, 2, 1}) {
                    TownVertex back = MoveVertex(v[k], copy);
                    for (auto &n : back.Normal) n = static_cast<int8_t>(-std::max<int>(n, -127));
                    out.push_back(back);
                }
            if (twinned)
                for (const auto &vertex : v) out.push_back(MoveVertex(twin(vertex), copy));
        }
        for (size_t k = 0; k + 2U < copy.Extra.size(); k += 3U) {
            out.push_back(MoveVertex(copy.Extra[k], copy));
            out.push_back(MoveVertex(copy.Extra[k + (mirrored ? 2U : 1U)], copy));
            out.push_back(MoveVertex(copy.Extra[k + (mirrored ? 1U : 2U)], copy));
        }
    }
    return out;
}

// The pieces for this draw added to it: their vertices after its own in each binding, their
// triangles after its own indices (16-bit), its geometry no longer the cached source mesh's. Every
// piece for the draw is worked out from the draw as the game gave it, then all added at once.
// The renderer keeps what it has made of a draw's geometry (its vertices packed for it, on the GPU) by
// the geometry's identity and content version; a draw without them is packed and uploaded again for
// every pass of every picture. What the town adds or changes is the same from frame to frame, so it has
// an identity of its own, and its bytes are made once and shared. Without it the child's Market by day
// uploads about 34 MB of vertices a frame, against 67 KB in Hyrule Field.
uint64_t TownGeometryId(uint64_t a, uint64_t b, uint64_t c = 0U) {
    uint64_t hash = 0x544F574E47454F4DULL;   // "TOWNGEOM"
    for (const uint64_t value : {a, b, c}) {
        hash ^= value + 0x9E3779B97F4A7C15ULL + (hash << 6U) + (hash >> 2U);
        hash *= 0xFF51AFD7ED558CCDULL;
        hash ^= hash >> 33U;
    }
    return hash | 1ULL;
}
// TRIAEVUM_VR_TOWN_GEOMETRY_IDS=0: no identity, packed and uploaded every pass (for comparison)
bool TownGeometryIds() {
    static const bool on = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TOWN_GEOMETRY_IDS");
        return value == nullptr || value[0] != '0';
    }();
    return on;
}

bool TownInOwnBox(int scene, const float (&low)[2], const float (&high)[2]);

// ownBoxesOnly: the draw is one an edit in Blender replaces but where the area's own boxes are (gTownOwnBoxes) - only
// the triangles that reach into those
void AddTownPieces(Oot3dPicaVulkanDrawPlan &plan, int scene, bool ownBoxesOnly = false) {
    if (plan.CompositionDomain != Oot3dNativeGame::Oot3dPicaCompositionDomain::Scene ||
        plan.Composition.NativeActorGeometry || !plan.Indexed || !plan.IndicesAre16Bit || plan.Textures.empty() ||
        plan.State.Topology == Oot3dNativeGame::Oot3dPicaPrimitiveTopology::TriangleStrip ||
        plan.State.Topology == Oot3dNativeGame::Oot3dPicaPrimitiveTopology::TriangleFan)
        return;
    const uint64_t texture = plan.Textures.front().NativeContentHash;
    std::vector<const TownPiece *> matching;
    for (const auto &piece : TownPieces())
        if (piece.Scene == scene && piece.TextureHash == texture && piece.VertexCount == plan.VertexCount)
            matching.push_back(&piece);
    if (matching.empty()) return;
    Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *bindings[4];
    static std::set<uint64_t> reported;
    if (!TownLayout(plan, bindings, plan)) {
        if (reported.insert(texture).second)
            std::fprintf(stderr, "TRIAEVUM_VR town: scene %d's draw (texture 0x%016llX) is not laid out as expected: "
                                 "no walls added\n", scene, static_cast<unsigned long long>(texture));
        return;
    }
    const size_t existing = bindings[0]->ResolvedBytes().size() / 12U;
    if ((bindings[1] != nullptr && bindings[1]->ResolvedBytes().size() / 3U != existing) ||
        (bindings[2] != nullptr && bindings[2]->ResolvedBytes().size() / 4U != existing) ||
        bindings[3]->ResolvedBytes().size() / 4U != existing)
        return;
    // The same each frame while the scene's draw is the same: worked out once - the copies read up
    // to thousands of the draw's triangles
    struct Cached {
        uint32_t Address = 0U;
        size_t Existing = 0U;
        std::vector<TownVertex> Triangles;
    };
    static std::unordered_map<const TownPiece *, Cached> cache;
    std::vector<TownVertex> added;
    for (const TownPiece *piece : matching) {
        auto &cached = cache[piece];
        if (cached.Address != bindings[0]->SourcePhysicalAddress || cached.Existing != existing ||
            cached.Triangles.empty()) {
            cached.Address = bindings[0]->SourcePhysicalAddress;
            cached.Existing = existing;
            cached.Triangles = PieceTriangles(*piece, plan, bindings, existing);
            if (piece->ShadeMatch && bindings[2] != nullptr) {
                float sum[3] = {};
                size_t counted = 0U;
                const auto &box = piece->ShadeFrom;
                for (size_t v = 0; v < existing; ++v) {
                    const TownVertex own = ReadTownVertex(bindings, v);
                    if (own.Position[0] < box[0] || own.Position[0] > box[1] || own.Position[1] < box[2] || own.Position[1] > box[3] ||
                        own.Position[2] < box[4] || own.Position[2] > box[5])
                        continue;
                    for (int c = 0; c < 3; ++c) sum[c] += static_cast<float>(own.Colour[c]);
                    ++counted;
                }
                if (counted != 0U)
                    for (auto &made : cached.Triangles)
                        for (int c = 0; c < 3; ++c)
                            made.Colour[c] = static_cast<uint8_t>(std::clamp(
                                std::round(static_cast<float>(made.Colour[c]) / 130.0F * sum[c] / static_cast<float>(counted)), 0.0F, 255.0F));
                std::fprintf(stderr, "TRIAEVUM_VR town: scene %d - a made wall shaded as %zu of the draw's own vertices (%.0f %.0f %.0f)\n", scene,
                             counted, counted != 0U ? sum[0] / static_cast<float>(counted) : 0.0F,
                             counted != 0U ? sum[1] / static_cast<float>(counted) : 0.0F, counted != 0U ? sum[2] / static_cast<float>(counted) : 0.0F);
            }
        }
        added.insert(added.end(), cached.Triangles.begin(), cached.Triangles.end());
    }
    if (ownBoxesOnly) {
        std::vector<TownVertex> kept;
        for (size_t i = 0; i + 3U <= added.size(); i += 3U) {
            float low[2] = {1.0e9F, 1.0e9F}, high[2] = {-1.0e9F, -1.0e9F};
            for (size_t k = i; k < i + 3U; ++k) {
                low[0] = std::min(low[0], added[k].Position[0]), high[0] = std::max(high[0], added[k].Position[0]);
                low[1] = std::min(low[1], added[k].Position[2]), high[1] = std::max(high[1], added[k].Position[2]);
            }
            // The edited child garden extends west to x -896: a return
            // at -489 would end in mid-air through the house's planter.
            if ((scene == 27 || scene == 28) && texture == 0xC0FC00E170479C5CULL &&
                low[0] == -489.0F && high[0] == -489.0F && low[1] >= 2155.0F && high[1] <= 2258.0F)
                continue;
            if (TownInOwnBox(scene, low, high)) kept.insert(kept.end(), added.begin() + static_cast<std::ptrdiff_t>(i),
                                                            added.begin() + static_cast<std::ptrdiff_t>(i + 3U));
        }
        added.swap(kept);
    }
    std::vector<std::array<float, 6>> hides;
    for (const TownPiece *piece : matching) hides.insert(hides.end(), piece->Hide.begin(), piece->Hide.end());
    if ((added.empty() && hides.empty()) ||
        existing + added.size() - static_cast<size_t>(-plan.BaseVertex) > 0xFFFFU)
        return;
    // Made once for this geometry (the draw's own identity and content version) and shared from then on
    struct Built {
        std::shared_ptr<const std::vector<uint8_t>> Bytes[4], Indices;
        uint32_t VertexCount = 0U;
    };
    static std::map<std::tuple<int, uint64_t, uint64_t, uint64_t, uint32_t>, Built> builtCache;
    const bool keyed = plan.GeometryIdentityAvailable && TownGeometryIds();
    const auto builtKey = std::make_tuple(scene, texture, plan.GeometryIdentity, plan.GeometryContentVersion, plan.VertexCount);
    const uint64_t builtIdentity = TownGeometryId(plan.GeometryIdentity, static_cast<uint64_t>(scene), texture);
    const uint64_t builtIndexVersion = TownGeometryId(plan.GeometryContentVersion, 1U, texture);
    if (keyed) {
        if (const auto built = builtCache.find(builtKey); built != builtCache.end()) {
            for (int k = 0; k < 4; ++k)
                if (bindings[k] != nullptr) {
                    bindings[k]->Bytes.clear();
                    bindings[k]->SharedBytes = built->second.Bytes[k];
                    bindings[k]->ContentVersion = 0U;
                    bindings[k]->ContentVersionAvailable = false;
                }
            plan.IndexBytes.clear();
            plan.SharedIndexBytes = built->second.Indices;
            plan.IndexContentVersion = builtIndexVersion;
            plan.IndexContentVersionAvailable = true;
            plan.VertexCount = built->second.VertexCount;
            plan.GeometryIdentity = builtIdentity;
            return;
        }
    }
    auto &positions = bindings[0]->MutableBytes();
    std::vector<uint8_t> noNormals;   // The draw's own normal: none to add
    auto &normals = bindings[1] != nullptr ? bindings[1]->MutableBytes() : noNormals;
    std::vector<uint8_t> noColours;   // The draw's own colour: none to add
    auto &colours = bindings[2] != nullptr ? bindings[2]->MutableBytes() : noColours;
    // Daytime paving bakes the blue stall's shadow into six corners. Blend
    // back towards the adjoining street, retaining shade against the house.
    if (kMarketMoves && scene == 32 && texture == 0xF4AA8AC54696524EULL && plan.VertexCount == 1089U) {
        for (size_t i = 0; i < existing && 4 * i + 4 <= colours.size(); ++i) {
            float p[3];
            std::memcpy(p, positions.data() + i * 12, sizeof(p));
            if (std::abs(p[1]) > 1 || (std::abs(p[0]-178) > 1 && std::abs(p[0]-296) > 1)) continue;
            const int z = static_cast<int>(std::lround(p[2]));
            const uint8_t light = z == 373 ? 139 : z == 432 ? 105 : z == 491 && p[0] > 250 ? 56 : 0;
            if (light && colours[i*4] < light) std::fill_n(colours.data() + i * 4, 3, light);
        }
    }
    auto &uvs = bindings[3]->MutableBytes();
    std::vector<uint8_t> indices(plan.ResolvedIndexBytes().begin(), plan.ResolvedIndexBytes().end());
    indices.resize(static_cast<size_t>(plan.VertexCount) * 2U);
    // A hidden triangle: its corners all the first's - nothing drawn
    for (size_t i = 0; i + 6U <= indices.size() && !hides.empty(); i += 6U) {
        uint16_t t[3];
        std::memcpy(t, indices.data() + i, sizeof(t));
        bool hidden = false;
        for (const auto &box : hides) {
            bool inside = true;
            for (int k = 0; k < 3 && inside; ++k) {
                const int64_t at = static_cast<int64_t>(t[k]) + plan.BaseVertex;
                if (at < 0 || static_cast<size_t>(at) >= existing) { inside = false; break; }
                const TownVertex v = ReadTownVertex(bindings, static_cast<size_t>(at));
                inside = v.Position[0] >= box[0] && v.Position[0] <= box[1] && v.Position[1] >= box[2] &&
                         v.Position[1] <= box[3] && v.Position[2] >= box[4] && v.Position[2] <= box[5];
            }
            hidden = hidden || inside;
        }
        if (hidden) t[1] = t[2] = t[0], std::memcpy(indices.data() + i, t, sizeof(t));
    }
    const auto append = [](std::vector<uint8_t> &bytes, const void *data, size_t size) {
        const auto *p = static_cast<const uint8_t *>(data);
        bytes.insert(bytes.end(), p, p + size);
    };
    for (size_t i = 0; i < added.size(); ++i) {
        const auto &v = added[i];
        append(positions, v.Position, 12U);
        append(normals, v.Normal, 3U);
        append(colours, v.Colour, 4U);
        append(uvs, v.Uv, 4U);
        // An index names the vertex the buffer holds at index + BaseVertex
        const auto index = static_cast<uint16_t>(static_cast<int64_t>(existing + i) - plan.BaseVertex);
        append(indices, &index, 2U);
    }
    plan.SharedIndexBytes.reset();
    plan.IndexBytes = std::move(indices);
    plan.IndexContentVersionAvailable = false;
    plan.IndexContentVersion = 0U;
    plan.VertexCount += static_cast<uint32_t>(added.size());
    plan.GeometryIdentityAvailable = false;
    if (keyed) {
        // Kept: the bytes shared, and an identity of its own - another geometry than the game's of that identity
        Built built;
        for (int k = 0; k < 4; ++k)
            if (bindings[k] != nullptr) {
                built.Bytes[k] = std::make_shared<const std::vector<uint8_t>>(std::move(bindings[k]->Bytes));
                bindings[k]->Bytes.clear();
                bindings[k]->SharedBytes = built.Bytes[k];
            }
        built.Indices = std::make_shared<const std::vector<uint8_t>>(std::move(plan.IndexBytes));
        plan.IndexBytes.clear();
        plan.SharedIndexBytes = built.Indices;
        built.VertexCount = plan.VertexCount;
        plan.IndexContentVersion = builtIndexVersion;
        plan.IndexContentVersionAvailable = true;
        plan.GeometryIdentity = builtIdentity;
        plan.GeometryIdentityAvailable = true;
        if (builtCache.size() > 512U) builtCache.clear();   // A scene's draws are a few dozen; never without bound
        builtCache.emplace(builtKey, std::move(built));
    }
    if (reported.insert(texture ^ 0x5A5AULL).second)
        std::fprintf(stderr, "TRIAEVUM_VR town: scene %d - %zu triangles added to the draw of texture 0x%016llX\n",
                     scene, added.size() / 3U, static_cast<unsigned long long>(texture));
}

// ---- The backdrops ----------------------------------------------------------------------------
// What lies past the town's open ends (the market beyond the street, Hyrule Field beyond the
// drawbridge) as a picture taken in that scene in first person, the head level, from where you
// arrive there: drawn past the opening as a copy of one of this scene's draws (its shader, its
// light and fog, the eyes' transform as every draw) with the picture for its texture, a draw of
// its own just after it (in the ids the game's draws leave free: oot3d_native_pica_submission.h). Its
// wall stands Distance ahead of the point the picture was taken from (that point carried into
// this scene's world) and is as wide and high as the picture's view there, so from that point
// it lines up exactly, and from down the street as a painted wall would. It stops at the
// skyline, column by column (the picture's alpha: 0 where its sky was), so this scene's own sky
// stays above the roofs it shows.
struct TownBackdrop {
    int Scene;
    uint64_t SourceTexture;          // the draw it follows: its first texture's hash, its index count
    uint32_t SourceCount;
    const char *Picture;             // data/vr_backdrops/<Picture>.png (RGBA, sides multiples of 8, <= 1024)
    Vec Eye;                         // where the picture was taken from, in this scene's world
    float Yaw;                       // the way it looked (OoT yaw, radians: 0 faces +z)
    float Left, Right, Down, Up;     // its view's tangents (kPicture...: the PC test headset's)
    float Distance;
    std::array<float, 3> Light;      // its scene's light as it was taken (the room shader's c82)
    float Bottom = -1.0e9F;          // the wall's foot (world y): none below (seen through water)
    // Seen only through an opening (a doorway: its two foot corners and its top, world): each frame just
    // the part of the picture the eye sees through it is drawn - none of it round the building
    bool Through = false;
    Vec PortalA{}, PortalB{};
    float PortalTop = 0.0F;
    // Laid on the shape of the land it shows (TRIAEVUM_VR_FIELD_SHAPE=1, a test): each point of the picture
    // put where its sight line from Eye meets that scene's written meshes (data/vr_town/scene_<n>.twn,
    // moved ShapeShiftZ on in z into this world) instead of on the flat wall - from Eye it looks the same,
    // from anywhere else the hills stand at their own distances (no wall bending as the head moves)
    int ShapeScene = -1;
    float ShapeShiftZ = 0.0F;
    // Near the gate (seen from the bridge, out to the sides past the picture's own view): that scene's own meshes drawn
    // in the ShapeKeep boxes (x0 x1 z0 z1, this world) with ShapeTint, and the picture only where its land lies outside
    // ShapeNearBox, the rectangle round them
    std::vector<std::array<float, 4>> ShapeKeep;
    std::array<float, 4> ShapeNearBox{};
    std::array<float, 3> ShapeTint{1.0F, 1.0F, 1.0F};
    // (ShapeKeep boxes from this one on: only the scene's plain meshes - far off its fences and overlays, on another
    // program's draw, would show their cut-out parts as grey sheets)
    size_t ShapeKeepPlainFrom = SIZE_MAX;
};

// The PC test headset's pictures (TRIAEVUM_VR_DUMP), which the backdrops are taken with: the fake
// headset's eye is 50 degrees left and right, 45 up and 50 down (gfx_vulkan_openxr.cpp), its
// picture 2100 x 2200 with square pixels - the 0.153 more above and below than the eye's view
// Measured: a picture of a chart drawn exactly as wide as the view from where it was taken
constexpr float kPictureSide = 1.19175359F, kPictureUp = 1.15262F, kPictureDown = 1.34437F;

// The room shader's light (c82, the light's colour: as the floor draws trace) and the vertex
// colour that draws a picture as it is under the market's noon light (0.51, 0.51, 0.43): the
// draw multiplies the picture by colour x light (measured with the chart: 128 drew 1.03x red and
// green, 0.855x blue). A backdrop's colour is that times the noon light over the light it was
// taken in, so it is drawn as taken under the light it was taken in, and under this scene's own
// light as it changes (a dusk tints it, as it does the street).
constexpr float kNoonShade = 124.0F, kNoonLight = 0.5098F;

// Hyrule Field from the drawbridge: all of it drawn as its own meshes (scene 81), and no picture of it. Off: its
// picture, with those meshes near the gate alone.
constexpr bool kWholeField = true;
constexpr float kFieldShiftZ = 2244.0F;   // its world in the Market Entrance's: this much on in z

// Its light through the day: the ambient light and the haze - where it begins, where it is whole, its colour
struct FieldLight {
    float Near, Far;
    std::array<float, 3> Ambient, Haze;
};
std::atomic<uint16_t> gTownDayTime{0x8000U};   // the game's clock, as of its last update

// Dawn, day, dusk and night
constexpr FieldLight kFieldLights[4] = {
    {200.0F, 48000.0F, {0.408F, 0.408F, 0.239F}, {0.686F, 0.510F, 0.239F}},
    {800.0F, 56000.0F, {0.510F, 0.510F, 0.427F}, {0.510F, 0.647F, 0.686F}},
    {200.0F, 48000.0F, {0.467F, 0.200F, 0.039F}, {0.467F, 0.267F, 0.267F}},
    {40.0F, 40000.0F, {0.157F, 0.239F, 0.467F}, {0.0F, 0.0F, 0.118F}},
};
// Under the storm at the ruined town's gate, as the field has it there
constexpr FieldLight kStormFieldLights[4] = {
    {200.0F, 10000.0F, {0.349F, 0.200F, 0.310F}, {0.059F, 0.008F, 0.059F}},
    {400.0F, 16000.0F, {0.510F, 0.310F, 0.310F}, {0.078F, 0.020F, 0.078F}},
    {200.0F, 10000.0F, {0.408F, 0.200F, 0.310F}, {0.059F, 0.020F, 0.027F}},
    {40.0F, 6000.0F, {0.388F, 0.176F, 0.310F}, {0.059F, 0.008F, 0.027F}},
};
const FieldLight &FieldLightNoon() { return kFieldLights[1]; }

FieldLight FieldLightNow(bool storm) {
    const FieldLight (&lights)[4] = storm ? kStormFieldLights : kFieldLights;
    // When the game goes from one to the next
    struct Span {
        uint32_t From, To;
        int First, Second;
    };
    static constexpr Span kDay[] = {{0x0000U, 0x2AACU, 3, 3}, {0x2AACU, 0x4000U, 3, 0}, {0x4000U, 0x4AABU, 0, 0},
                                    {0x4AABU, 0x6000U, 0, 1}, {0x6000U, 0xA000U, 1, 1}, {0xA000U, 0xB556U, 1, 2},
                                    {0xB556U, 0xC001U, 2, 2}, {0xC001U, 0xD556U, 2, 3}, {0xD556U, 0x10000U, 3, 3}};
    const uint32_t now = gTownDayTime.load(std::memory_order_relaxed);
    for (const auto &span : kDay) {
        if (now >= span.To) continue;
        const float k = static_cast<float>(now - span.From) / static_cast<float>(span.To - span.From);
        const FieldLight &a = lights[span.First], &b = lights[span.Second];
        FieldLight out{a.Near + (b.Near - a.Near) * k, a.Far + (b.Far - a.Far) * k, a.Ambient, a.Haze};
        for (size_t c = 0; c < 3U; ++c) {
            out.Ambient[c] += (b.Ambient[c] - a.Ambient[c]) * k;
            out.Haze[c] += (b.Haze[c] - a.Haze[c]) * k;
        }
        return out;
    }
    return lights[3];
}

std::set<int> gMoatJoined;   // the scenes whose own water draws all of the moat (JoinMoat)

// A copy's haze set by distance: its host's table is made for the host's own street. Each entry stands for a depth, so
// for a distance ahead, by the projection's last two rows and the viewport's depth scale and offset.
void SetHaze(Oot3dPicaVulkanDrawPlan &copy, float hazeNear, float hazeFar) {
    const auto &floats = copy.VertexShader.Uniforms.Floats;
    const auto &viewport = copy.State.Viewport;
    auto &table = copy.FragmentShader.Uniforms.FogLut;
    if (floats.size() < 4U || viewport.DepthRange == 0.0F) return;
    const float zz = floats[2][2], zw = floats[2][3], wz = floats[3][2], ww = floats[3][3];
    const auto clearAt = [&](size_t entry) {
        float depth = static_cast<float>(entry) / static_cast<float>(table.size());
        if (copy.FragmentFeatures.FogFlip) depth = 1.0F - depth;
        float above, below;
        if (viewport.ZBuffering) {
            const float ratio = (depth - viewport.NearPlane) / viewport.DepthRange;
            above = zw - ratio * ww, below = zz - ratio * wz;
        } else {
            above = viewport.DepthRange * zw + viewport.NearPlane * ww - depth;
            below = viewport.DepthRange * zz + viewport.NearPlane * wz;
        }
        const float distance = std::fabs(below) > 1.0e-9F ? above / below : 1.0e9F;
        return distance < 0.0F ? 0.0F : std::clamp((hazeFar - distance) / (hazeFar - hazeNear), 0.0F, 1.0F);
    };
    float here = clearAt(0U);
    for (size_t entry = 0; entry < table.size(); ++entry) {
        const float next = clearAt(entry + 1U);
        table[entry] = {here, next - here};
        here = next;
    }
}

const std::vector<TownBackdrop> &TownBackdrops() {
    static const std::vector<TownBackdrop> backdrops = [] {
        std::vector<TownBackdrop> list;
        // The Market Entrance's floor (the big one, under the whole street: drawn whichever way you
        // look along it): the child's by day (27) and by night (28), the ruined town's (29)
        constexpr uint64_t kChildFloor = 0xFAF85B93CE2E6392ULL, kRuinedFloor = 0x18FCAA2F219B0002ULL;
        constexpr uint32_t kFloorCount = 195U;
        const float north = 3.14159265F;   // Towards the market: -z
        const std::array<float, 3> noon{0.5098F, 0.5098F, 0.42745F};
        // The market by day (scene 32 at noon, arrived from here: entrance 0x00B1): taken from Link's
        // eyes (-4, 41, 675) at the north end of its passage into the square, 55 units in from where
        // that passage begins - put at this street's north end (z 1813, its floor's edge), the
        // passage on the gap you see from the gate (x -230..129 there)
        list.push_back({27, kChildFloor, kFloorCount, "market_day", {-46.0F, 41.0F, 1758.0F}, north,
                        -kPictureSide, kPictureSide, -kPictureDown, kPictureUp, 600.0F, noon});
        // ... by night (scene 33 at 0xE000, its light 0.31, 0.45, 0.55): taken from (0, 40.5, 672)
        list.push_back({28, kChildFloor, kFloorCount, "market_night", {-42.0F, 40.5F, 1755.0F}, north,
                        -kPictureSide, kPictureSide, -kPictureDown, kPictureUp, 600.0F,
                        {0.3098F, 0.44706F, 0.54902F}});
        // ... ruined (scene 34, its light 0.43, 0.35, 0.33): adult Link's eyes (-4, 58.8, 725), 5 in from
        // the passage's start - this street's floor ends at z 1769.6 (the swirl over the castle left
        // out of the picture: this scene's sky has its own)
        list.push_back({29, kRuinedFloor, kFloorCount, "market_ruined", {-46.0F, 58.8F, 1764.6F}, north,
                        -kPictureSide, kPictureSide, -kPictureDown, kPictureUp, 600.0F,
                        {0.42745F, 0.34902F, 0.32941F}});
        // Hyrule Field past the drawbridge (scene 81 at noon, arrived from here: entrance 0x01FD), the
        // field seen from where Link arrives there: the child on the bridge (1, 39.7, 740), 338 short of
        // its end (here z 3322: the field's z + 2244; its chains painted out of the picture - this
        // bridge has its own), the adult past it (-6, 57.5, 1225). Its hills are thousands away.
        const float south = 0.0F;
        // The wall 4000 on: a flat picture seen from beside where it was taken looks bent; further off,
        // the same picture moves less as the head does
        list.push_back({27, kChildFloor, kFloorCount, "field_child", {1.0F, 39.7F, 2984.0F}, south,
                        -kPictureSide, kPictureSide, -kPictureDown, kPictureUp, 4000.0F, noon});
        list.back().ShapeScene = 81, list.back().ShapeShiftZ = 2244.0F;
        // (the field's own meshes near the gate: its moat bank, floor and water, its town wall out past this scene's,
        // its ground - in front from z 3150, beside this scene's moat and walls (x -880..1100) from the wall's face on)
        // (sides: past this scene's own walls, x -880..1100, from the wall's face; between its walls from just in front
        // of them, out from its own moat water's draw, x0 to x1 - its moat has no floor or water past that, and the sky
        // would show through)
        const auto nearGate = [&](float tint0, float tint1, float tint2, float x0, float x1) {
            list.back().ShapeKeep = {{-6000.0F, 6000.0F, 3150.0F, 6500.0F},
                                     {-6000.0F, -880.0F, 2900.0F, 3150.0F},
                                     {1100.0F, 6000.0F, 2900.0F, 3150.0F},
                                     {-880.0F, x0, 2950.0F, 3150.0F},
                                     {x1, 1100.0F, 2950.0F, 3150.0F}};
            list.back().ShapeNearBox = {-6000.0F, 6000.0F, 2900.0F, 6500.0F};
            list.back().ShapeTint = {tint0, tint1, tint2};
        };
        nearGate(1.0F, 1.0F, 1.0F, -190.0F, 490.0F);
        // (further out ahead, to Lon Lon Ranch and its hills: the picture's ranch walls are smeared sideways, where a
        // chain was painted out of it, and its hills are hazed for their distance - beside the near meshes they stood
        // out grey; the scene's own drawn instead, the picture just behind them for its trees)
        list.back().ShapeKeepPlainFrom = list.back().ShapeKeep.size();
        list.back().ShapeKeep.push_back({-4600.0F, 3000.0F, 6500.0F, 9000.0F});
        // (the ruined town's drawbridge is not down: a moat, its water at y -82 to z 3390, between the
        // gate and the field - the wall stops at -450, where the water's far edge hides it from the
        // gate, or the field would show through the water.
        // Its light is the ruined Entrance's own, 0.549 0.408 0.310, over 0.7: the field as it was taken, a
        // little darker - lit as at noon here it would be orange under the ruined light
        list.push_back({29, kRuinedFloor, kFloorCount, "field_adult", {-6.0F, 57.5F, 3469.0F}, south,
                        -kPictureSide, kPictureSide, -kPictureDown, kPictureUp, 4000.0F, {0.7843F, 0.5826F, 0.4429F},
                        -1200.0F});
        list.back().ShapeScene = 81, list.back().ShapeShiftZ = 2244.0F;
        // (the front box from z 3150: the field's bank drops from 0 to -140 between z 3244 and 3344, under this scene's
        // moat water; tinted to match the picture as drawn under this scene's light - the picture's field is orange-brown,
        // so the field's own green is tinted to it, as measured where the two meet)
        nearGate(0.62F, 0.31F, 0.42F, -239.0F, 894.0F);

        // The market (32 by day, 33 by night, 34 ruined) on its floor draw. Its roads leave the square
        // and stop at the floor's edge: east to the Temple of Time (x 1120, z -687..-451), north-west
        // and south-west to the back alley (x -884.5; z -687..-451 and 373..726), north to the castle
        // (z -1982.5, x -178..178).
        constexpr uint64_t kMarketFloor = 0xF4AA8AC54696524EULL, kRuinedMarketFloor = 0x41219AFB9D7AAEBEULL;
        constexpr uint32_t kMarketFloorCount = 1089U, kRuinedMarketFloorCount = 984U;
        const float east = 1.5707963F;
        // The Temple of Time's road (scenes 35, 36, 37 from the market: entrance 0x0171): its steps up to
        // the temple's grounds, seen from the first of them (Link arrives at their top and walks back down,
        // looking east). The market has the temple itself, far off (its own model: that scene's, 400 further
        // in x - so that scene lies 400 on in x from here): the temple is left out of the picture, which is
        // put where it was taken in this world, so the market's own temple stands where it was; the wall is
        // 700 on, at the temple's front, so the picture's grounds, steps and trees stand under it however
        // it is looked at. Nearer, the temple would hang over nothing.
        list.push_back({32, kMarketFloor, kMarketFloorCount, "temple_road_day", {999.0F, 54.6F, -420.0F}, east,
                        -kPictureSide, kPictureSide, -kPictureDown, kPictureUp, 700.0F, noon});
        list.push_back({33, kMarketFloor, kMarketFloorCount, "temple_road_night", {999.0F, 54.6F, -424.0F}, east,
                        -kPictureSide, kPictureSide, -kPictureDown, kPictureUp, 700.0F, {0.40784F, 0.40784F, 0.5098F}});
        list.push_back({34, kRuinedMarketFloor, kRuinedMarketFloorCount, "temple_road_ruined",
                        {999.0F, 72.2F, -432.0F}, east,   // Adult Link's eyes
                        -kPictureSide, kPictureSide, -kPictureDown, kPictureUp, 700.0F, {0.54902F, 0.3098F, 0.2F}});
        // The Temple of Time's doorway (scenes 35, 36, 37: its passage, floor y 110, ends at x 1640 on
        // nothing - black): the temple's hall as Link sees it coming in (scene 67, entrance 0x0053,
        // passers-by left out), just past the passage's end, looking in; its light as the scene's own
        // Indoors: as it was taken, day or night
        const float templeEast = 1.5707963F;
        list.push_back({35, 0x5C56B1B36559200BULL, 2211U, "temple_inside_child", {1700.0F, 150.0F, -1180.0F},
                        templeEast, -kPictureSide, kPictureSide, -kPictureDown, kPictureUp, 400.0F, noon});
        list.push_back({36, 0x5C56B1B36559200BULL, 2211U, "temple_inside_child", {1700.0F, 150.0F, -1180.0F},
                        templeEast, -kPictureSide, kPictureSide, -kPictureDown, kPictureUp, 400.0F,
                        {0.40784F, 0.40784F, 0.5098F}});
        list.push_back({37, 0x5C40494FD8FDF41EULL, 1773U, "temple_inside_adult", {1700.0F, 168.0F, -1180.0F},
                        templeEast, -kPictureSide, kPictureSide, -kPictureDown, kPictureUp, 400.0F,
                        {0.54902F, 0.3098F, 0.2F}});
        // ... seen only through the passage's far arch (x 1645, z -1250..-1110, up to y 330; a little
        // more each way): the front has no hall behind it, and the picture would otherwise show all round it
        for (size_t i = list.size() - 3U; i < list.size(); ++i) {
            list[i].Through = true;
            list[i].PortalA = {1645.0F, 100.0F, -1275.0F};
            list[i].PortalB = {1645.0F, 100.0F, -1085.0F};
            list[i].PortalTop = 345.0F;
        }
        // The back alley (scenes 30, 31 from the market: entrances 0x00AD on the right, 0x029A on the
        // left): Link arrives in its west or east arm 439 in from the arm's end (z 200), his eyes 41.2
        // high, looking along it - each put just past its street's end, looking west
        const float west = -1.5707963F;
        const Vec alleyRight{-914.5F, 41.2F, -569.0F}, alleyLeft{-914.5F, 41.2F, 550.0F};
        const std::array<float, 3> alleyDay{0.5098F, 0.5098F, 0.44706F}, alleyNight{0.44706F, 0.40784F, 0.60784F};
        list.push_back({32, kMarketFloor, kMarketFloorCount, "alley_right_day", alleyRight, west, -kPictureSide,
                        kPictureSide, -kPictureDown, kPictureUp, 500.0F, alleyDay});
        list.push_back({32, kMarketFloor, kMarketFloorCount, "alley_left_day", alleyLeft, west, -kPictureSide,
                        kPictureSide, -kPictureDown, kPictureUp, 500.0F, alleyDay});
        list.push_back({33, kMarketFloor, kMarketFloorCount, "alley_right_night", alleyRight, west, -kPictureSide,
                        kPictureSide, -kPictureDown, kPictureUp, 500.0F, alleyNight});
        list.push_back({33, kMarketFloor, kMarketFloorCount, "alley_left_night", alleyLeft, west, -kPictureSide,
                        kPictureSide, -kPictureDown, kPictureUp, 500.0F, alleyNight});
        return list;
    }();
    return backdrops;
}

uint32_t Morton8(uint32_t x, uint32_t y) {
    return (x & 1U) | ((y & 1U) << 1U) | ((x & 2U) << 1U) | ((y & 2U) << 2U) | ((x & 4U) << 2U) | ((y & 4U) << 3U);
}

// A backdrop's picture, loaded once: as the PICA's RGBA8 texture (8x8 tiles in Morton order, the
// bottom row first - as drawn; each pixel A B G R) and its solid runs (per 8 pixel column: the rows
// from the top where any of its pixels is solid, first row and the row past the last - the sky
// under an overhang, between two roofs, is left open)
struct BackdropPicture {
    bool Tried = false;
    uint16_t Width = 0, Height = 0;
    std::shared_ptr<const std::vector<uint8_t>> Native;
    std::vector<std::vector<std::pair<uint16_t, uint16_t>>> Runs;
    uint64_t Hash = 0;
};

const BackdropPicture *LoadBackdropPicture(const char *name) {
    static std::unordered_map<std::string, BackdropPicture> pictures;
    auto &picture = pictures[name];
    if (picture.Tried) return picture.Native != nullptr ? &picture : nullptr;
    picture.Tried = true;
    const std::string path = Fast::Vr::DataDirectory() + "/vr_backdrops/" + name + ".png";
    int width = 0, height = 0, channels = 0;
    stbi_uc *pixels = stbi_load(path.c_str(), &width, &height, &channels, 4);
    if (pixels == nullptr) {
        std::fprintf(stderr, "TRIAEVUM_VR town: no backdrop picture %s\n", path.c_str());
        return nullptr;
    }
    if (width <= 0 || height <= 0 || width % 8 != 0 || height % 8 != 0 || width > 1024 || height > 1024) {
        std::fprintf(stderr, "TRIAEVUM_VR town: the backdrop picture %s is %dx%d (sides multiples of 8, at most "
                             "1024 wanted)\n", path.c_str(), width, height);
        stbi_image_free(pixels);
        return nullptr;
    }
    const auto w = static_cast<uint32_t>(width), h = static_cast<uint32_t>(height);
    auto native = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(w) * h * 4U);
    uint64_t hash = 0xCBF29CE484222325ULL;
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            const stbi_uc *p = pixels + (static_cast<size_t>(y) * w + x) * 4U;
            const uint32_t row = h - 1U - y;
            const size_t at =
                (static_cast<size_t>((row / 8U) * (w / 8U) + x / 8U) * 64U + Morton8(x % 8U, row % 8U)) * 4U;
            uint8_t *q = native->data() + at;
            q[0] = 255U, q[1] = p[2], q[2] = p[1], q[3] = p[0];
            for (int c = 0; c < 4; ++c) hash = (hash ^ p[c]) * 0x100000001B3ULL;
        }
    picture.Runs.assign(w / 8U, {});
    for (uint32_t column = 0; column < w / 8U; ++column) {
        int start = -1;
        for (uint32_t y = 0; y <= h; ++y) {
            bool solid = false;
            for (uint32_t x = column * 8U; y < h && x < column * 8U + 8U && !solid; ++x)
                solid = pixels[(static_cast<size_t>(y) * w + x) * 4U + 3U] >= 128U;
            if (solid && start < 0) start = static_cast<int>(y);
            if (!solid && start >= 0) {
                picture.Runs[column].emplace_back(static_cast<uint16_t>(start), static_cast<uint16_t>(y));
                start = -1;
            }
        }
    }
    stbi_image_free(pixels);
    picture.Width = static_cast<uint16_t>(w), picture.Height = static_cast<uint16_t>(h);
    picture.Native = std::move(native);
    picture.Hash = hash ^ 0x42414B4452305053ULL;
    std::fprintf(stderr, "TRIAEVUM_VR town: backdrop picture %s, %ux%u\n", path.c_str(), w, h);
    return &picture;
}

// The game's room shader's uniforms (as traced: TRIAEVUM_VR_MESH_TRACE): c79 and c80 the first
// texture coordinate's matrix rows, c91.x the scale of its s16 coordinates
constexpr size_t kUniformTexcoordRowS = 79U, kUniformTexcoordRowT = 80U, kUniformTexcoordScale = 91U;

bool TownHasNeighbours(int scene);
struct TownMesh;
const std::vector<TownMesh> *LoadTownScene(int scene);

// The backdrops that have a ShapeScene laid on its land (on by default; TRIAEVUM_VR_FIELD_SHAPE=0 the flat wall)
bool BackdropShapeOn() {
    static const bool on = [] {
        const char *value = std::getenv("TRIAEVUM_VR_FIELD_SHAPE");
        return value == nullptr || std::atoi(value) != 0;
    }();
    return on;
}

// No point of a shaped picture further than this from where it was taken (the town's far plane is 8000:
// VrTownFarPlane - a point moved in along its own sight line looks the same from there, and that far off
// barely moves as the head does), none nearer than the other; one put behind the scene's own meshes no further than
// the last (those meshes reach 7700 - a picture pulled in nearer than them hid them)
constexpr float kShapeFarthest = 7700.0F, kShapeNearest = 30.0F, kShapeBank = 250.0F, kShapePushedFarthest = 7950.0F;
// With ShapeNearBox: how far below the picture's row where its land enters the box a skirt hangs (behind the scene's own
// meshes there, so the two overlap instead of meeting edge to edge - seen from beside the picture's eye the edges part
// and the sky showed between), and how far past the box's edge it is put (behind the meshes, not in them)
constexpr float kShapeSkirtRows = 64.0F, kShapeSkirtBeyond = 1.03F;

// A picture's land: for points of the picture every 8 pixels (u from U0 to U1 - past its sides too, for the
// columns mirrored out there - v 0..1 down) how far along the picture's forward its sight line meets the land
struct BackdropShape {
    bool Tried = false, Have = false;
    float U0 = -0.75F, U1 = 1.75F;
    float StepU = 0.0F, StepV = 0.0F;
    size_t Columns = 0U, Rows = 0U;
    std::vector<float> Along;
    float At(float u, float v) const {
        const float fc = std::clamp((u - U0) / StepU, 0.0F, static_cast<float>(Columns - 1U));
        const float fr = std::clamp(v / StepV, 0.0F, static_cast<float>(Rows - 1U));
        const auto c0 = std::min(static_cast<size_t>(fc), Columns - 2U), r0 = std::min(static_cast<size_t>(fr), Rows - 2U);
        const float a = fc - static_cast<float>(c0), b = fr - static_cast<float>(r0);
        const auto value = [&](size_t c, size_t r) { return Along[r * Columns + c]; };
        return (value(c0, r0) * (1.0F - a) + value(c0 + 1U, r0) * a) * (1.0F - b) +
               (value(c0, r0 + 1U) * (1.0F - a) + value(c0 + 1U, r0 + 1U) * a) * b;
    }
};

const BackdropShape *ShapeFor(const TownBackdrop &backdrop, uint16_t width, uint16_t height);

// This scene draw's backdrops, each as a draw of its own to follow it
constexpr uint64_t kTownDrawStep = 8U;   // (at most 7 of the town's own draws after one of the game's)
uint64_t AddTownBackdrops(const Oot3dPicaVulkanDrawPlan &plan, int scene, std::vector<Oot3dPicaVulkanDrawPlan> &extra) {
    if (plan.Textures.size() != 1U || !plan.Indexed) return 0U;
    const uint64_t texture = plan.Textures.front().NativeContentHash;
    static std::set<const TownBackdrop *> reported;
    uint32_t index = 0U;
    uint64_t added = 0U;
    for (const auto &backdrop : TownBackdrops()) {
        ++index;
        if (added + 1U >= kTownDrawStep) break;
        if (backdrop.Scene != scene || backdrop.SourceTexture != texture || backdrop.SourceCount != plan.VertexCount)
            continue;
        // The town's own neighbours drawn as they are, TownLinks: no pictures of them - the Market,
        // the Temple of Time's road, the back alley
        if (TownHasNeighbours(scene) && (std::strncmp(backdrop.Picture, "market_", 7U) == 0 ||
                                          std::strncmp(backdrop.Picture, "temple_road_", 12U) == 0 ||
                                          std::strncmp(backdrop.Picture, "alley_", 6U) == 0))
            continue;
        // Hyrule Field, where its own meshes are drawn: no picture at all
        if (kWholeField && std::strncmp(backdrop.Picture, "field_", 6U) == 0) continue;
        const BackdropPicture *picture = LoadBackdropPicture(backdrop.Picture);
        if (picture == nullptr) continue;
        const auto &floats = plan.VertexShader.Uniforms.Floats;
        const float scale = floats[kUniformTexcoordScale][0];
        const auto &rowS = floats[kUniformTexcoordRowS], &rowT = floats[kUniformTexcoordRowT];
        const float determinant = rowS[0] * rowT[1] - rowS[1] * rowT[0];
        if (!(scale > 0.0F) || std::fabs(determinant) < 1.0e-6F) continue;
        Oot3dPicaVulkanDrawPlan copy = plan;
        Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *bindings[4];
        if (!TownLayout(copy, bindings, copy) || bindings[2] == nullptr) {
            if (reported.insert(&backdrop).second)
                std::fprintf(stderr, "TRIAEVUM_VR town: scene %d's backdrop %s: its draw is not laid out as expected\n",
                             scene, backdrop.Picture);
            continue;
        }
        // No other per-vertex data than these: their vertices replaced
        bool others = false;
        for (const auto &b : copy.VertexBindings)
            if (b.InputRate == Oot3dNativeGame::Oot3dPicaVertexInputRate::PerVertex &&
                std::none_of(std::begin(bindings), std::end(bindings), [&](const auto *own) { return own == &b; }))
                others = true;
        if (others) continue;
        // The wall: forward, right and up of the picture's view
        const Vec forward{std::sin(backdrop.Yaw), 0.0F, std::cos(backdrop.Yaw)};
        const Vec right{-std::cos(backdrop.Yaw), 0.0F, std::sin(backdrop.Yaw)};
        // (laid on its land: BackdropShapeOn)
        const BackdropShape *shape = BackdropShapeOn() && backdrop.ShapeScene >= 0 && !backdrop.Through
                                         ? ShapeFor(backdrop, picture->Width, picture->Height)
                                         : nullptr;
        // (pushed: a point whose land lies inside ShapeNearBox put just past the box's edge on its sight line - the skirt)
        // (spanned: the rows spanTop..spanBottom of the piece it is a corner of - see below)
        float spanTop = -1.0F, spanBottom = -1.0F;
        const auto at = [&](float u, float v, bool pushed = true) {   // (u across 0..1 from the left, v down 0..1 from the top)
            const float tx = backdrop.Left + (backdrop.Right - backdrop.Left) * u;
            const float ty = backdrop.Up - (backdrop.Up - backdrop.Down) * v;
            float along = shape != nullptr ? shape->At(u, v) : backdrop.Distance;
            // (and one inside a ShapeKeep box past it - land the scene's meshes draw further out - put just behind its own
            // land: the meshes cover it, and what only the picture has, a tree, stands where it is)
            if (pushed && shape != nullptr && !backdrop.ShapeKeep.empty()) {
                const float dx = forward[0] + tx * right[0], dz = forward[2] + tx * right[2];
                const float x = backdrop.Eye[0] + along * dx, z = backdrop.Eye[2] + along * dz;
                const auto in = [&](const std::array<float, 4> &box) { return x >= box[0] && x <= box[1] && z >= box[2] && z <= box[3]; };
                const float length = std::sqrt(dx * dx + ty * ty + dz * dz);
                if (in(backdrop.ShapeNearBox)) {
                    // (past the box's edge - and past any ShapeKeep box that point lies in, or it stood in front of
                    // that box's meshes)
                    const auto edgeOf = [&](const std::array<float, 4> &box) {
                        float edge = 1.0e9F;
                        if (std::fabs(dx) > 1.0e-6F) edge = std::min(edge, (box[dx > 0.0F ? 1 : 0] - backdrop.Eye[0]) / dx);
                        if (std::fabs(dz) > 1.0e-6F) edge = std::min(edge, (box[dz > 0.0F ? 3 : 2] - backdrop.Eye[2]) / dz);
                        return edge;
                    };
                    float edge = edgeOf(backdrop.ShapeNearBox) * kShapeSkirtBeyond;
                    for (const auto &keep : backdrop.ShapeKeep) {
                        const float kx = backdrop.Eye[0] + edge * dx, kz = backdrop.Eye[2] + edge * dz;
                        if (kx >= keep[0] && kx <= keep[1] && kz >= keep[2] && kz <= keep[3] &&
                            (keep[0] < backdrop.ShapeNearBox[0] || keep[1] > backdrop.ShapeNearBox[1] ||
                             keep[2] < backdrop.ShapeNearBox[2] || keep[3] > backdrop.ShapeNearBox[3]))
                            edge = std::max(edge, edgeOf(keep) * kShapeSkirtBeyond);
                    }
                    along = std::min(std::max(along, edge), kShapePushedFarthest / length);
                } else if (std::any_of(backdrop.ShapeKeep.begin(), backdrop.ShapeKeep.end(), in)) {
                    // (behind the farthest land its piece's rows show: a piece is flat between its rows, and one from
                    // the ranch's top down to the nearer ground in front cut through the scene's own walls)
                    if (spanTop >= 0.0F)
                        for (float r = spanTop; r <= spanBottom + 1.0e-4F; r += 8.0F / static_cast<float>(picture->Height))
                            along = std::max(along, shape->At(u, std::min(r, spanBottom)));
                    along = std::min(along * kShapeSkirtBeyond, kShapePushedFarthest / length);
                }
            }
            Vec p;
            for (int i = 0; i < 3; ++i)
                p[i] = backdrop.Eye[i] + along * (forward[i] + tx * right[i] + (i == 1 ? ty : 0.0F));
            return p;
        };
        // The texture coordinate for a point of the picture: its matrix undone, then its scale
        const auto uv = [&](float u, float v, int16_t out[2]) {
            const float s = u - rowS[3], t = (1.0F - v) - rowT[3];
            const float a = (s * rowT[1] - t * rowS[1]) / determinant, b = (rowS[0] * t - rowT[0] * s) / determinant;
            out[0] = ClampUv(std::round(a / scale)), out[1] = ClampUv(std::round(b / scale));
        };
        // Built once and kept (all but one seen through an opening, which follows the eye): the bytes shared from then
        // on with an identity of their own, so the renderer packs them once
        struct BuiltBackdrop {
            std::shared_ptr<const std::vector<uint8_t>> Bytes[4], Indices;
            uint32_t IndexCount = 0U;
            size_t Pieces = 0U;
        };
        static std::map<std::tuple<const TownBackdrop *, std::array<float, 7>, bool>, BuiltBackdrop> builtBackdrops;
        const auto builtKey = std::make_tuple(&backdrop, std::array<float, 7>{scale, rowS[0], rowS[1], rowS[3], rowT[0], rowT[1], rowT[3]},
                                              shape != nullptr);
        const auto builtAt = backdrop.Through ? builtBackdrops.end() : builtBackdrops.find(builtKey);
        std::vector<TownVertex> vertices;
        std::vector<uint16_t> indices;
        const float w = picture->Width, h = picture->Height;
        // (the picture's row where the wall meets Bottom: nothing below it)
        // (laid on its land, its ground is where it is - past the ruined town's moat - and none of it shows through
        // the water: all of it drawn, or the near ground was left out and the sky showed below the field)
        const float lowest = shape != nullptr ? 1.0F
                             : std::min(1.0F, (backdrop.Up - (backdrop.Bottom - backdrop.Eye[1]) / backdrop.Distance) /
                                                  (backdrop.Up - backdrop.Down));
        // Seen through an opening: the part of the picture the eye sees through it (its corners
        // carried from the eye onto the picture's wall), a twentieth more each way for the head's lean;
        // from behind the opening, or with it edge on, none of it
        float seenU0 = 0.0F, seenU1 = 1.0F, seenV0 = 0.0F, seenV1 = 1.0F;
        if (backdrop.Through) {
            float eye[3], lookAt[3], up[3];
            if (!VrSubmittedView(eye, lookAt, up)) continue;
            seenU0 = seenV0 = 1.0e9F, seenU1 = seenV1 = -1.0e9F;
            bool behind = false;
            for (int corner = 0; corner < 4 && !behind; ++corner) {
                const Vec &foot = corner < 2 ? backdrop.PortalA : backdrop.PortalB;
                const Vec p{foot[0], (corner & 1) != 0 ? backdrop.PortalTop : foot[1], foot[2]};
                const Vec d{p[0] - eye[0], p[1] - eye[1], p[2] - eye[2]};
                const float along = Dot(d, forward);
                if (along < 5.0F) {
                    behind = true;
                    break;
                }
                // The wall: Distance ahead of the picture's own eye
                const float k = (backdrop.Distance + (backdrop.Eye[0] - eye[0]) * forward[0] + (backdrop.Eye[2] - eye[2]) * forward[2]) / along;
                const Vec hit{eye[0] + d[0] * k, eye[1] + d[1] * k, eye[2] + d[2] * k};
                const float tx = ((hit[0] - backdrop.Eye[0]) * right[0] + (hit[2] - backdrop.Eye[2]) * right[2]) / backdrop.Distance;
                const float ty = (hit[1] - backdrop.Eye[1]) / backdrop.Distance;
                const float u = (tx - backdrop.Left) / (backdrop.Right - backdrop.Left);
                const float v = (backdrop.Up - ty) / (backdrop.Up - backdrop.Down);
                seenU0 = std::min(seenU0, u), seenU1 = std::max(seenU1, u);
                seenV0 = std::min(seenV0, v), seenV1 = std::max(seenV1, v);
            }
            if (behind) continue;
            seenU0 -= 0.05F, seenU1 += 0.05F, seenV0 -= 0.05F, seenV1 += 0.05F;
            if (seenU1 <= 0.0F || seenU0 >= 1.0F || seenV1 <= 0.0F || seenV0 >= 1.0F) continue;
        }
        // The draw's kept turn: its triangles' corner order about their normal, summed up (its ground, seen from above,
        // dominates) - each piece then given the one order that faces the picture's eye, both only edge on (seen
        // from beside the eye, a piece nearly along the sight line may turn its back)
        bool keepToward = true;
        const bool culled = copy.State.CullMode != Oot3dNativeGame::Oot3dPicaCullMode::KeepAll;
        if (culled && builtAt == builtBackdrops.end()) {
            const auto source = copy.ResolvedIndexBytes();
            const size_t count = bindings[0]->ResolvedBytes().size() / 12U;
            double up = 0.0;
            for (size_t i = 0; i + 6U <= source.size() && i / 2U + 3U <= copy.VertexCount; i += 6U) {
                uint16_t t[3];
                std::memcpy(t, source.data() + i, sizeof(t));
                Vec q[3];
                bool inside = true;
                for (int k = 0; k < 3 && inside; ++k) {
                    const int64_t at = static_cast<int64_t>(t[k]) + copy.BaseVertex;
                    inside = at >= 0 && static_cast<size_t>(at) < count;
                    if (inside) {
                        const TownVertex v = ReadTownVertex(bindings, static_cast<size_t>(at));
                        q[k] = {v.Position[0], v.Position[1], v.Position[2]};
                    }
                }
                if (!inside) continue;
                up += (q[1][2] - q[0][2]) * (q[2][0] - q[0][0]) - (q[1][0] - q[0][0]) * (q[2][2] - q[0][2]);
            }
            keepToward = up >= 0.0;
        }
        // A piece of column from u0 to u1, rows v0 to v1 (its texture from tu0 to tu1)
        // (drop: its lower corners that far below - the bank under a shaped picture's nearest ground)
        // (texture: its texture's row for all of it, the picture's own rows if below 0 - a skirt drawn out from one row)
        const auto quad = [&](float u0, float u1, float v0, float v1, float tu0, float tu1, float drop = 0.0F,
                              float texture = -1.0F) {
            if (vertices.size() + 4U > 65535U) return;   // (16-bit indices)
            const auto first = static_cast<uint16_t>(vertices.size());
            for (const auto &[u, tu, v] : {std::tuple{u0, tu0, v1}, std::tuple{u1, tu1, v1},
                                           std::tuple{u1, tu1, v0}, std::tuple{u0, tu0, v0}}) {
                TownVertex vertex{};
                const Vec p = at(u, v);
                std::copy(p.begin(), p.end(), vertex.Position);
                vertex.Normal[1] = 127;
                for (int c = 0; c < 3; ++c)
                    vertex.Colour[c] = static_cast<uint8_t>(std::clamp(
                        std::round(kNoonShade * kNoonLight / std::max(backdrop.Light[c], 0.05F)), 0.0F, 255.0F));
                vertex.Colour[3] = 255U;
                uv(tu, texture >= 0.0F ? texture : v, vertex.Uv);
                vertices.push_back(vertex);
            }
            vertices[first].Position[1] -= drop, vertices[first + 1U].Position[1] -= drop;   // (the two lower corners)
            // (a piece any corner of which was put behind the scene's meshes: all four as far off as the furthest - one
            // flat across the meshes' edge would stand half in front of them, a row of grey teeth along the ground)
            if (shape != nullptr && !backdrop.ShapeKeep.empty()) {
                float furthest = 0.0F, distance[4];
                bool moved = false;
                int k = 0;
                for (const auto &[u, v] : {std::pair{u0, v1}, std::pair{u1, v1}, std::pair{u1, v0}, std::pair{u0, v0}}) {
                    const float *q = vertices[first + static_cast<size_t>(k)].Position;
                    const Vec raw = at(u, v, false);
                    moved = moved || std::fabs(raw[0] - q[0]) + std::fabs(raw[2] - q[2]) > 0.01F;
                    distance[k] = std::sqrt((q[0] - backdrop.Eye[0]) * (q[0] - backdrop.Eye[0]) + (q[1] - backdrop.Eye[1]) * (q[1] - backdrop.Eye[1]) +
                                            (q[2] - backdrop.Eye[2]) * (q[2] - backdrop.Eye[2]));
                    furthest = std::max(furthest, distance[k]);
                    ++k;
                }
                if (moved)
                    for (k = 0; k < 4; ++k) {
                        float *q = vertices[first + static_cast<size_t>(k)].Position;
                        const float scale = furthest / std::max(distance[k], 1.0F);
                        for (int i = 0; i < 3; ++i) q[i] = backdrop.Eye[i] + (q[i] - backdrop.Eye[i]) * scale;
                    }
            }
            const auto corner = [&](size_t k) {
                const float *q = vertices[first + k].Position;
                return Vec{q[0], q[1], q[2]};
            };
            const Vec a = corner(0U), e1 = corner(1U), e2 = corner(2U), e3 = corner(3U);
            const Vec d1{e1[0] - a[0], e1[1] - a[1], e1[2] - a[2]}, d2{e3[0] - a[0], e3[1] - a[1], e3[2] - a[2]};
            const Vec n{d1[1] * d2[2] - d1[2] * d2[1], d1[2] * d2[0] - d1[0] * d2[2], d1[0] * d2[1] - d1[1] * d2[0]};
            const Vec middle{0.5F * (a[0] + e2[0]), 0.5F * (a[1] + e2[1]), 0.5F * (a[2] + e2[2])};
            const Vec toEye{backdrop.Eye[0] - middle[0], backdrop.Eye[1] - middle[1], backdrop.Eye[2] - middle[2]};
            const float facing = Dot(n, toEye) / std::max(1.0e-6F, std::sqrt(Dot(n, n) * Dot(toEye, toEye)));
            static constexpr uint16_t kOne[6] = {0, 1, 2, 0, 2, 3}, kOther[6] = {0, 2, 1, 0, 3, 2};
            if (!culled) {
                for (const uint16_t i : kOne) indices.push_back(static_cast<uint16_t>(first + i));
                return;
            }
            // (n: the order 0-1-3 turns about it, the same as 0-1-2)
            const bool edgeOn = std::fabs(facing) < 0.2F;
            if (edgeOn || (facing > 0.0F) == keepToward)
                for (const uint16_t i : kOne) indices.push_back(static_cast<uint16_t>(first + i));
            if (edgeOn || (facing > 0.0F) != keepToward)
                for (const uint16_t i : kOther) indices.push_back(static_cast<uint16_t>(first + i));
        };
        // (laid on its land: in pieces every 32 of the picture's rows, the same rows in every column - no
        // crack where columns meet - each piece's corners on the land)
        const float shapeRows = 32.0F / static_cast<float>(picture->Height);
        const auto column = [&](float u0, float u1, float v0, float v1, float tu0, float tu1) {
            v1 = std::min({v1, lowest, seenV1});
            v0 = std::max(v0, seenV0);
            if (!(v0 < v1)) return;
            if (shape == nullptr) {
                quad(u0, u1, v0, v1, tu0, tu1);
                return;
            }
            // Inside ShapeNearBox the scene's own meshes are drawn: the column ends kShapeSkirtRows below the first row,
            // from the picture's top, whose land enters it - those rows put behind the meshes (at)
            const bool cut = !backdrop.ShapeKeep.empty();
            if (cut) {
                const float middle = 0.5F * (u0 + u1);
                const auto &box = backdrop.ShapeNearBox;
                const auto inside = [&](float v) {
                    const Vec p = at(middle, v, false);
                    return p[0] >= box[0] && p[0] <= box[1] && p[2] >= box[2] && p[2] <= box[3];
                };
                const float step = 8.0F / h;
                float entry = 1.0F;
                for (float v = 0.0F; v <= 1.0F + 0.5F * step; v += step)
                    if (inside(std::min(v, 1.0F))) {
                        float beyond = std::max(0.0F, v - step), within = std::min(v, 1.0F);
                        for (int k = 0; k < 12; ++k) {
                            const float mid = 0.5F * (beyond + within);
                            (inside(mid) ? within : beyond) = mid;
                        }
                        entry = beyond;
                        break;
                    }
                if (v0 >= entry) return;
                if (v1 > entry) {
                    v1 = entry;
                    // (drawn out from the row above where it enters: that land's colour, not the nearer things the
                    // picture shows below it - put out past the box they stood in front of the meshes' far edge)
                    quad(u0, u1, entry, std::min(1.0F, entry + kShapeSkirtRows / h), tu0, tu1, 0.0F,
                         std::max(0.0F, entry - 1.0F / h));
                }
            }
            for (float a = v0; a < v1;) {
                const float b = std::min(v1, (std::floor(a / shapeRows + 1.0e-4F) + 1.0F) * shapeRows);
                spanTop = a, spanBottom = b;
                quad(u0, u1, a, b, tu0, tu1);
                spanTop = spanBottom = -1.0F;
                a = b;
            }
            // (its bottom edge hangs down as a bank: the picture's nearest ground is a little ahead of where it was
            // taken, and past the ruined town's moat the sky would show under it, between the water and that ground)
            if (!cut && v1 >= 0.999F) quad(u0, u1, 1.0F, 1.0F, tu0, tu1, kShapeBank);
        };
        if (builtAt == builtBackdrops.end()) {
        // (each a hair wider than its 8 pixels: neighbours of other heights overlap, no crack between)
        const float hair = 0.25F / w;
        const size_t columns = picture->Runs.size();
        for (size_t c = 0; c < columns; ++c)
            for (const auto &[top, bottom] : picture->Runs[c]) {
                if (static_cast<float>(c * 8U + 8U) / w < seenU0 || static_cast<float>(c * 8U) / w > seenU1) continue;
                const float u0 = static_cast<float>(c * 8U) / w - hair, u1 = static_cast<float>(c * 8U + 8U) / w + hair;
                column(u0, u1, static_cast<float>(top) / h, static_cast<float>(bottom) / h, u0, u1);
            }
        // Past its sides, below the horizon, its edge drawn out half as wide again (the texture's edge
        // column: seen from behind where it was taken from, the picture is narrower than the eye's view;
        // above the horizon a building drawn out would streak)
        // From its outermost columns with something in them: a picture may be cut down to its middle
        const float horizon = backdrop.Up / (backdrop.Up - backdrop.Down);
        size_t firstColumn = columns, lastColumn = 0U;
        for (size_t c = 0; c < columns; ++c)
            if (!picture->Runs[c].empty()) firstColumn = std::min(firstColumn, c), lastColumn = std::max(lastColumn, c);
        if (firstColumn < columns && !backdrop.Through) {   // None round an opening's picture
            const float left = static_cast<float>(firstColumn * 8U) / w, right = static_cast<float>(lastColumn * 8U + 8U) / w;
            // Hyrule Field's: its own columns mirrored out past each side, half its width, each with its own
            // skyline - its edge column drawn out would look smeared from beside the gate
            if (std::strncmp(backdrop.Picture, "field_", 6) == 0) {
                const size_t reach = std::min<size_t>(columns / 2U, lastColumn - firstColumn + 1U);
                for (size_t k = 0; k < reach; ++k) {
                    const float step = 8.0F / w;
                    const size_t from = firstColumn + k, to = lastColumn - k;
                    for (const auto &[top, bottom] : picture->Runs[from])
                        column(left - step * static_cast<float>(k + 1) - hair, left - step * static_cast<float>(k) + hair,
                               static_cast<float>(top) / h, static_cast<float>(bottom) / h,
                               static_cast<float>(from * 8U + 8U) / w, static_cast<float>(from * 8U) / w);
                    for (const auto &[top, bottom] : picture->Runs[to])
                        column(right + step * static_cast<float>(k) - hair, right + step * static_cast<float>(k + 1) + hair,
                               static_cast<float>(top) / h, static_cast<float>(bottom) / h,
                               static_cast<float>(to * 8U + 8U) / w, static_cast<float>(to * 8U) / w);
                }
            } else
            for (const auto &[top, bottom] : picture->Runs[firstColumn])
                column(left - 0.5F, left, std::max(static_cast<float>(top) / h, horizon), static_cast<float>(bottom) / h,
                       left + 0.5F / w, left + 0.5F / w);
            if (std::strncmp(backdrop.Picture, "field_", 6) != 0)
            for (const auto &[top, bottom] : picture->Runs[lastColumn])
                column(right, right + 0.5F, std::max(static_cast<float>(top) / h, horizon),
                       static_cast<float>(bottom) / h, right - 0.5F / w, right - 0.5F / w);
        }
        }
        BuiltBackdrop made;
        const BuiltBackdrop *built = builtAt != builtBackdrops.end() ? &builtAt->second : &made;
        if (builtAt == builtBackdrops.end()) {
            if (vertices.empty()) continue;
            const auto pack = [&](size_t offset, size_t size) {
                auto bytes = std::make_shared<std::vector<uint8_t>>();
                bytes->reserve(vertices.size() * size);
                for (const auto &vertex : vertices) {
                    const auto *p = reinterpret_cast<const uint8_t *>(&vertex) + offset;
                    bytes->insert(bytes->end(), p, p + size);
                }
                return std::shared_ptr<const std::vector<uint8_t>>(std::move(bytes));
            };
            made.Bytes[0] = pack(offsetof(TownVertex, Position), 12U);
            made.Bytes[1] = pack(offsetof(TownVertex, Normal), 3U);
            made.Bytes[2] = pack(offsetof(TownVertex, Colour), 4U);
            made.Bytes[3] = pack(offsetof(TownVertex, Uv), 4U);
            auto packed = std::make_shared<std::vector<uint8_t>>(indices.size() * 2U);
            std::memcpy(packed->data(), indices.data(), packed->size());
            made.Indices = std::move(packed);
            made.IndexCount = static_cast<uint32_t>(indices.size());
            made.Pieces = vertices.size() / 4U;
            if (!backdrop.Through) built = &(builtBackdrops[builtKey] = std::move(made));
        }
        for (int k = 0; k < 4; ++k)
            if (bindings[k] != nullptr) {
                bindings[k]->Bytes.clear();
                bindings[k]->SharedBytes = built->Bytes[k];
                bindings[k]->ContentVersion = 0U;
                bindings[k]->ContentVersionAvailable = false;
            }
        copy.IndexBytes.clear();
        copy.SharedIndexBytes = built->Indices;
        copy.IndicesAre16Bit = true;
        copy.BaseVertex = 0;
        copy.VertexCount = built->IndexCount;
        if (backdrop.Through) {
            copy.IndexContentVersion = 0U;
            copy.IndexContentVersionAvailable = false;
            copy.GeometryIdentityAvailable = false;
        } else {
            const auto identity = TownGeometryId(reinterpret_cast<uintptr_t>(built), 5U);
            copy.IndexContentVersion = identity;
            copy.IndexContentVersionAvailable = TownGeometryIds();
            copy.GeometryIdentity = identity;
            copy.GeometryContentVersion = 1U;
            copy.GeometryIdentityAvailable = TownGeometryIds();
        }
        copy.SubmissionId = plan.SubmissionId + 1U + added++;   // (the free ids after it)
        copy.Composition.TemporalIdentity = {};
        // No fog: the picture has its own scene's, and this one's would wash it out at its distance
        for (auto &entry : copy.FragmentShader.Uniforms.FogLut) entry = {1.0F, 0.0F};
        auto &binding = copy.Textures.front();
        binding.State.Width = picture->Width, binding.State.Height = picture->Height;
        binding.State.Format = 0U, binding.State.Type = 0U;   // RGBA8, 2D
        binding.State.WrapS = binding.State.WrapT = 0U;       // Clamped to the edge
        binding.State.MinLinear = binding.State.MagLinear = true, binding.State.MipLinear = false;
        binding.State.LodBiasRaw = 0, binding.State.MinMipLevel = binding.State.MaxMipLevel = 0U;
        binding.State.PhysicalAddress = 0xF0000000U + index * 0x00400000U;   // None of the 3DS's
        binding.NativeBytes.clear();
        binding.SharedNativeBytes = picture->Native;
        binding.NativeContentHash = binding.NativeBaseLevelContentHash = picture->Hash;
        binding.NativeContentHashAvailable = binding.NativeBaseLevelContentHashAvailable = true;
        binding.CopyReferences.clear();
        if (reported.insert(&backdrop).second)
            std::fprintf(stderr, "TRIAEVUM_VR town: scene %d - backdrop %s (1 draw, %zu pieces, %u triangles%s) after the draw "
                                 "of texture 0x%016llX\n", scene, backdrop.Picture, built->Pieces, built->IndexCount / 3U,
                         backdrop.Through ? ", rebuilt as the eye moves" : ", built once",
                         static_cast<unsigned long long>(texture));
        extra.push_back(std::move(copy));
    }
    return added;   // The submission ids taken after the draw's own
}

// ---- The town as one place --------------------------------------------------------------------
// The game loads the back alley, the Temple of Time's outside, the Market and the Market Entrance
// one at a time, each built for its fixed camera with nothing (or a rough stand-in) past its exits.
// Here each is drawn with its neighbours' own room meshes where they stand: the real streets and
// buildings past an exit, right from anywhere (a flat picture is right from one spot only). The
// crossing itself is still the game's: its fade, then the next area with its people.
// A neighbour's meshes are game data, so none are in the source: the running game writes them once
// on the PC (TRIAEVUM_VR_TOWN_DUMP=1: each scene's room draws to data/vr_town/scene_<n>.twn) and they
// are read from there (on the Quest too, from the same files).
struct MeshVertex {
    float Position[3];
    int8_t Normal[3];
    uint8_t Colour[4];
    float St[2];   // the texture's own coordinates (the draw's texture matrix and scale applied)
};

struct TownTexture {
    Oot3dNativeGame::Oot3dPicaTextureState State;
    uint64_t Hash = 0U, BaseHash = 0U;
    std::shared_ptr<const std::vector<uint8_t>> Bytes;
    uint32_t Address = 0U;   // One of its own, none of the 3DS's
};

struct TownMesh {
    std::shared_ptr<TownTexture> Texture;
    uint64_t FragmentKey = 0U;   // the draw's fragment program (its combiner and alpha test)
    uint8_t Cull = 0U;
    uint8_t Class = 0U;          // 1 blended, 2 its fragment program discards (alpha test), 4 writes depth
    float Light[3] = {1.0F, 1.0F, 1.0F};
    std::vector<MeshVertex> Vertices;
    std::vector<uint32_t> Indices;
};

constexpr uint32_t kTownFileMagic = 0x314E5754U;   // "TWN1"

template <typename T> void Put(std::ofstream &out, const T &value) {
    out.write(reinterpret_cast<const char *>(&value), sizeof(T));
}
template <typename T> bool Get(std::ifstream &in, T *value) {
    return static_cast<bool>(in.read(reinterpret_cast<char *>(value), sizeof(T)));
}

// An area edited in Blender: its meshes, written by town_blender/export_to_game.py to
// data/vr_town/override/scene_<n>.twn (read as the pseudo scene 1000 + n), drawn in place of everything the
// Market drew there (its own room, the courtyard and every neighbour's piece), and its collision
// (scene_<n>_collision.twc) in place of the merged one. TRIAEVUM_VR_TOWN_OVERRIDE=0: not used.
constexpr int kTownOverrideScene = 1000;

std::string TownOverridePath(int scene, const char *suffix) {
    return Fast::Vr::DataDirectory() + "/vr_town/override/scene_" + std::to_string(scene) + suffix;
}

std::map<int, std::set<uint64_t>> gTownNative;   // An edited area's own draws left as they were: by texture
// ... and where its own triangles stay (x0 x1 z0 z1, its frame): every own triangle reaching into one of these boxes is
// drawn as the game draws it, with what the code adds there; the edit is cut out of them
std::map<int, std::vector<std::array<float, 4>>> gTownOwnBoxes;

// A triangle (its corners' x and z) reaching into one of the scene's own boxes
bool TownInOwnBox(int scene, const float (&low)[2], const float (&high)[2]) {
    const auto found = gTownOwnBoxes.find(scene);
    if (found == gTownOwnBoxes.end()) return false;
    for (const auto &box : found->second)
        if (high[0] >= box[0] && low[0] <= box[1] && high[1] >= box[2] && low[1] <= box[3]) return true;
    return false;
}

bool TownOverrideOn() {
    static const bool off = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TOWN_OVERRIDE");
        return value != nullptr && value[0] == '0';
    }();
    return !off;
}

// Pieces added to a room in Blender and nothing else (the castle courtyard's mirrored garden wall): the room
// stays as the game draws it; these pieces are drawn beside it. data/vr_town/override/scene_<n>_added.twn, read as
// the pseudo scene 2000 + n.
constexpr int kTownAddedScene = 2000;

std::string TownScenePath(int scene) {
    if (scene >= kTownAddedScene) return TownOverridePath(scene - kTownAddedScene, "_added.twn");
    if (scene >= kTownOverrideScene) return TownOverridePath(scene - kTownOverrideScene, ".twn");
    return Fast::Vr::DataDirectory() + "/vr_town/scene_" + std::to_string(scene) + ".twn";
}

uint8_t FragmentClass(const Oot3dPicaVulkanDrawPlan &plan) {
    uint8_t value = 0U;
    if (plan.State.OutputMerger.Blend.Enabled) value |= 1U;
    if (plan.ResolvedFragmentShaderSource().find("discard") != std::string_view::npos) value |= 2U;
    if (plan.State.OutputMerger.Depth.WriteEnabled) value |= 4U;
    return value;
}

// Draws laid out as a room's that are no part of it: the targeting arrow over what Link can target
// (texture 0x5D33899D5DE62A0F, 418 wide, 345 high, in its own frame round 0, 0, 0 - two draws, solid
// and blended). A town dump can catch it (the Market's and the back alley's by day): drawn in their
// neighbours as scenery, it would stand giant in the middle of the Market. Neither dumped nor drawn
// from a file.
bool TownNotScenery(uint64_t texture) {
    // ... and a tall alpha-tested shape (texture 0x32AA4DE52461AE2A, up to y 3700 over the Market, mirrored
    // either side) that the game draws only in some views: not scenery either
    return texture == 0x5D33899D5DE62A0FULL || texture == 0x32AA4DE52461AE2AULL;
}

// The area's triangles, a room's or an object's
bool SceneryDraw(const Oot3dPicaVulkanDrawPlan &plan) {
    return plan.CompositionDomain == Oot3dNativeGame::Oot3dPicaCompositionDomain::Scene && plan.Indexed && plan.IndicesAre16Bit &&
           !plan.Textures.empty() && plan.State.Topology != Oot3dNativeGame::Oot3dPicaPrimitiveTopology::TriangleStrip &&
           plan.State.Topology != Oot3dNativeGame::Oot3dPicaPrimitiveTopology::TriangleFan;
}
// A plain room draw: the world's own triangles (no actor's), laid out as the town's meshes are
bool RoomDraw(const Oot3dPicaVulkanDrawPlan &plan) { return SceneryDraw(plan) && !plan.Composition.NativeActorGeometry; }

// TRIAEVUM_VR_TOWN_DUMP=1: the scene's room draws, each once, written to its file two seconds after
// the last new one (turn round in the scene first: a mesh out of view may not be drawn)
void DumpTownDraw(Oot3dPicaVulkanDrawPlan &plan, int scene) {
    static int dumping = -1;
    static bool dirty = false;
    static std::map<std::tuple<uint64_t, uint32_t, uint32_t>, TownMesh> meshes;
    static auto lastAdded = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const auto write = [&] {
        if (!dirty || dumping < 0) return;
        dirty = false;
        std::error_code ignored;
        std::filesystem::create_directories(Fast::Vr::DataDirectory() + "/vr_town", ignored);
        std::ofstream out(TownScenePath(dumping), std::ios::binary | std::ios::trunc);
        if (!out) {
            std::fprintf(stderr, "TRIAEVUM_VR town dump: cannot write %s\n", TownScenePath(dumping).c_str());
            return;
        }
        // Each texture once: many meshes share one
        std::vector<const TownTexture *> textures;
        for (const auto &[key, mesh] : meshes)
            if (std::find(textures.begin(), textures.end(), mesh.Texture.get()) == textures.end())
                textures.push_back(mesh.Texture.get());
        Put(out, kTownFileMagic);
        Put(out, static_cast<int32_t>(dumping));
        Put(out, static_cast<uint32_t>(textures.size()));
        for (const TownTexture *texture : textures) {
            const auto &s = texture->State;
            Put(out, texture->Hash), Put(out, texture->BaseHash);
            Put(out, s.Width), Put(out, s.Height), Put(out, s.Format), Put(out, s.Type), Put(out, s.WrapS), Put(out, s.WrapT);
            Put(out, static_cast<uint8_t>(s.MinLinear)), Put(out, static_cast<uint8_t>(s.MagLinear));
            Put(out, static_cast<uint8_t>(s.MipLinear)), Put(out, s.LodBiasRaw), Put(out, s.MinMipLevel), Put(out, s.MaxMipLevel);
            Put(out, static_cast<uint32_t>(texture->Bytes->size()));
            out.write(reinterpret_cast<const char *>(texture->Bytes->data()), static_cast<std::streamsize>(texture->Bytes->size()));
        }
        Put(out, static_cast<uint32_t>(meshes.size()));
        size_t triangles = 0U;
        for (const auto &[key, mesh] : meshes) {
            const auto at = std::find(textures.begin(), textures.end(), mesh.Texture.get()) - textures.begin();
            Put(out, static_cast<uint32_t>(at)), Put(out, mesh.FragmentKey), Put(out, mesh.Cull), Put(out, mesh.Class);
            Put(out, mesh.Light);
            Put(out, static_cast<uint32_t>(mesh.Vertices.size())), Put(out, static_cast<uint32_t>(mesh.Indices.size()));
            out.write(reinterpret_cast<const char *>(mesh.Vertices.data()),
                      static_cast<std::streamsize>(mesh.Vertices.size() * sizeof(MeshVertex)));
            out.write(reinterpret_cast<const char *>(mesh.Indices.data()),
                      static_cast<std::streamsize>(mesh.Indices.size() * sizeof(uint32_t)));
            triangles += mesh.Indices.size() / 3U;
        }
        std::fprintf(stderr, "TRIAEVUM_VR town dump: scene %d - %zu meshes, %zu textures, %zu triangles written to %s\n",
                     dumping, meshes.size(), textures.size(), triangles, TownScenePath(dumping).c_str());
    };
    if (scene != dumping) {
        write();
        meshes.clear();
        dumping = scene;
    }
    if (dirty && now - lastAdded > std::chrono::seconds(2)) write();
    if (!RoomDraw(plan) || TownNotScenery(plan.Textures.front().NativeContentHash)) return;
    auto &binding = plan.Textures.front();
    const auto bytes = binding.ResolvedNativeBytes();
    if (bytes.empty() || !binding.CopyReferences.empty() || !binding.NativeContentHashAvailable) return;
    const auto key = std::make_tuple(binding.NativeContentHash, plan.VertexCount, plan.IndexPhysicalAddress);
    if (meshes.contains(key)) return;
    Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *bindings[4];
    if (!TownLayout(plan, bindings, plan)) return;
    const auto &floats = plan.VertexShader.Uniforms.Floats;
    if (floats.size() <= kUniformTexcoordScale) return;
    const float scale = floats[kUniformTexcoordScale][0];
    const auto &rowS = floats[kUniformTexcoordRowS], &rowT = floats[kUniformTexcoordRowT];
    // A normal or a colour of the whole draw: its per-instance attribute's one value
    const auto whole = [&](uint8_t location, uint8_t *out, size_t size) {
        for (const auto &a : plan.VertexAttributes) {
            if (a.Location != location) continue;
            for (const auto &b : plan.VertexBindings)
                if (b.Binding == a.Binding && b.ResolvedBytes().size() >= a.ByteOffset + size)
                    std::memcpy(out, b.ResolvedBytes().data() + a.ByteOffset, size);
        }
    };
    TownMesh mesh;
    const size_t count = bindings[0]->ResolvedBytes().size() / 12U;
    if (count == 0U || bindings[3]->ResolvedBytes().size() / 4U < count ||
        (bindings[1] != nullptr && bindings[1]->ResolvedBytes().size() / 3U < count) ||
        (bindings[2] != nullptr && bindings[2]->ResolvedBytes().size() / 4U < count))
        return;
    int8_t wholeNormal[3] = {0, 127, 0};
    uint8_t wholeColour[4] = {255U, 255U, 255U, 255U};
    if (bindings[1] == nullptr) whole(1U, reinterpret_cast<uint8_t *>(wholeNormal), 3U);
    if (bindings[2] == nullptr) whole(2U, wholeColour, 4U);
    mesh.Vertices.resize(count);
    for (size_t v = 0; v < count; ++v) {
        auto &out = mesh.Vertices[v];
        std::memcpy(out.Position, bindings[0]->ResolvedBytes().data() + v * 12U, 12U);
        if (bindings[1] != nullptr) std::memcpy(out.Normal, bindings[1]->ResolvedBytes().data() + v * 3U, 3U);
        else std::memcpy(out.Normal, wholeNormal, 3U);
        if (bindings[2] != nullptr) std::memcpy(out.Colour, bindings[2]->ResolvedBytes().data() + v * 4U, 4U);
        else std::memcpy(out.Colour, wholeColour, 4U);
        int16_t raw[2];
        std::memcpy(raw, bindings[3]->ResolvedBytes().data() + v * 4U, 4U);
        const float a = static_cast<float>(raw[0]) * scale, b = static_cast<float>(raw[1]) * scale;
        out.St[0] = rowS[0] * a + rowS[1] * b + rowS[3];
        out.St[1] = rowT[0] * a + rowT[1] * b + rowT[3];
    }
    const auto indices = plan.ResolvedIndexBytes();
    for (size_t i = 0; i + 6U <= indices.size() && i / 2U + 3U <= plan.VertexCount; i += 6U) {
        uint16_t t[3];
        std::memcpy(t, indices.data() + i, sizeof(t));
        bool inside = true;
        for (uint16_t index : t) inside = inside && static_cast<size_t>(static_cast<int>(index) + plan.BaseVertex) < count;
        if (!inside || t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) continue;
        for (uint16_t index : t) mesh.Indices.push_back(static_cast<uint32_t>(static_cast<int>(index) + plan.BaseVertex));
    }
    if (mesh.Indices.empty()) return;
    // Its texture: shared with the other meshes drawn with it
    for (const auto &[otherKey, other] : meshes)
        if (other.Texture->Hash == binding.NativeContentHash) mesh.Texture = other.Texture;
    if (mesh.Texture == nullptr) {
        auto texture = std::make_shared<TownTexture>();
        texture->State = binding.State;
        texture->Hash = binding.NativeContentHash;
        texture->BaseHash = binding.NativeBaseLevelContentHashAvailable ? binding.NativeBaseLevelContentHash : binding.NativeContentHash;
        texture->Bytes = std::make_shared<std::vector<uint8_t>>(bytes.begin(), bytes.end());
        mesh.Texture = std::move(texture);
    }
    mesh.FragmentKey = plan.FragmentShader.StateKey;
    mesh.Cull = static_cast<uint8_t>(plan.State.CullMode);
    mesh.Class = FragmentClass(plan);
    if (floats.size() > 82U)
        for (int c = 0; c < 3; ++c) mesh.Light[c] = floats[82][static_cast<size_t>(c)];
    meshes.emplace(key, std::move(mesh));
    dirty = true;
    lastAdded = now;
}

// A scene's written meshes, read once (none: no file - reported once)
// Work in the joined town's coordinates once at load time. Reuse the existing
// atlases, lighting and draw batches, including the night palette.
// Match the grain of the horizontal timber above the bench. Reading the
// beam's UVs keeps this in the same draw on both versions of the town atlas.
static void AddMarketBench(TownMesh &mesh) {
    float s0 = 1, s1 = 0, t0 = 1, t1 = 0;
    for (const auto &v : mesh.Vertices) {
        const auto &p = v.Position;
        if (std::abs(p[2] - 517.5F) > 0.5F || p[1] < 83 || p[1] > 91 ||
            p[0] < 183 || p[0] > 279 || v.Normal[2] != -127) continue;
        s0 = std::min(s0, v.St[0]);
        s1 = std::max(s1, v.St[0]);
        t0 = std::min(t0, v.St[1]);
        t1 = std::max(t1, v.St[1]);
    }
    if (s1 <= s0 || t1 <= t0) return;
    const auto timber = [&](Vec low, Vec high, int grain) {
        for (int axis = 0; axis < 3; ++axis) {
            const int u = (axis + 1) % 3, v = (axis + 2) % 3;
            for (int side : {-1, 1}) {
                const uint32_t first = static_cast<uint32_t>(mesh.Vertices.size());
                for (unsigned corner = 0; corner < 4; ++corner) {
                    MeshVertex p{};
                    p.Position[axis] = side > 0 ? high[axis] : low[axis];
                    p.Position[u] = (corner & 1) ? high[u] : low[u];
                    p.Position[v] = (corner & 2) ? high[v] : low[v];
                    p.Normal[axis] = static_cast<int8_t>(side * 127);
                    const int length = grain == v ? v : u;
                    const float along = p.Position[length] - low[length];
                    p.St[0] = (corner & (length == u ? 2 : 1)) ? s0 : s1;
                    p.St[1] = t0 + (t1 - t0) * along / 96;
                    const uint8_t shade = axis == 1 ? (side > 0 ? 190 : 84) : axis == 0 ? 122 : 155;
                    p.Colour[0] = shade;
                    p.Colour[1] = shade * 9 / 10;
                    p.Colour[2] = shade * 3 / 4;
                    p.Colour[3] = 255;
                    mesh.Vertices.push_back(p);
                }
                const auto a = first + (side > 0 ? 1 : 2), b = first + (side > 0 ? 2 : 1);
                mesh.Indices.insert(mesh.Indices.end(), {first, a, b, b, a, first + 3});
            }
        }
    };
    for (float x : {162.0F, 238.0F}) {
        timber({x, 0, 489}, {x+5, 17, 494}, 1);
        timber({x, 0, 509}, {x+5, 41, 514}, 1);
        timber({x, 13, 487}, {x+5, 17, 509}, 2);
    }
    timber({167, 6, 501}, {238, 10, 505}, 0);
    for (float z : {486.0F, 494.0F, 502.0F}) timber({155, 17, z}, {250, 20, z+7}, 0);
    for (float y : {25.0F, 33.0F}) timber({155, y, 506}, {250, y+7, 509}, 0);
}

// The gate and square have separate copies of the daytime Market mesh.
// Move the blue stall in the gate view and omit it from the square. The
// timber framing on the house behind the stall reaches forward to z=517.
static void MoveBlueStall(TownMesh &mesh, bool gate) {
    const uint64_t texture = mesh.Texture->Hash;
    // Older town exports pack the fence and canopy into the same atlas.
    constexpr uint64_t combined = 0x9FDEDA549327AA3FULL;
    if (gate && (texture == 0x1BC2008496701A1EULL || texture == combined)) {
        // The counter replaces two fence panels. Retain the end posts and
        // the fence collision so the player cannot walk through the goods.
        size_t out = 0;
        for (size_t i = 0; i + 2 < mesh.Indices.size(); i += 3) {
            float z = 0;
            bool garden = true;
            for (unsigned k = 0; k < 3; ++k) {
                const auto &p = mesh.Vertices[mesh.Indices[i + k]].Position;
                garden &= p[0] < -180 && p[0] > -195;
                z += p[2] / 3;
            }
            if (garden && z > 2332 && z < 2469) continue;
            for (unsigned k = 0; k < 3; ++k) mesh.Indices[out++] = mesh.Indices[i + k];
        }
        mesh.Indices.resize(out);
        for (auto &v : mesh.Vertices) {
            auto &p = v.Position;
            if (p[0] < -180 && p[0] > -195 && p[2] > 2257 && p[2] < 2332)
                p[2] -= 23 * std::min(1.0F, (p[2] - 2257) / 64);
        }
        if (texture != combined) return;
    }
    const bool wood = texture == 0x097A33011BDF7F95ULL;
    const bool cloth = texture == 0x03DA38489FC4D153ULL || texture == combined;
    const bool leaves = texture == 0xAB5FB853009E3305ULL;
    if (gate && !wood && !cloth && !leaves && texture != 0x115B375630AFC366ULL && texture != 0x20ADD980E3BB3CDDULL) return;
    if (!gate && texture != 0xD1A38508B1109A8AULL && texture != 0xED2BA3D7F3125807ULL && texture != 0x5AF0B741FD6291EFULL) return;
    // Slide the planter and flowers back into the garden, clear of the canopy.
    if (gate && (wood || leaves || cloth)) {
        for (auto &v : mesh.Vertices) {
            auto &p = v.Position;
            if (p[0] >= -286 && p[0] <= -215 && p[1] < 65 && p[2] >= 2260 && p[2] <= 2543)
                p[0] -= 105;
        }
    }
    if (leaves) return;
    const bool frame = !wood && !cloth && texture != 0xD1A38508B1109A8AULL;
    bool moved = false;
    std::vector<uint32_t> original;
    original.swap(mesh.Indices);
    const size_t end = original.size();
    mesh.Indices.reserve(end + 640);
    for (size_t i = 0; i + 2 < end; i += 3) {
        MeshVertex face[3];
        bool stall = true;
        for (int k = 0; k < 3; ++k) {
            auto &v = face[k];
            v = mesh.Vertices[original[i + k]];
            const auto &p = v.Position;
            if (p[0] < 144 || p[0] > 335 || p[1] > 119 || p[2] < 391 || p[2] > 518.5F ||
                (p[2] > 516 && p[1] < 111)) {
                stall = false;
                break;
            }
            const float x = p[0];
            v.Position[0] = -158 - (p[2] - 400);
            v.Position[2] = 2400 + (x - 250);
            std::swap(v.Normal[0], v.Normal[2]);
            v.Normal[0] = -v.Normal[0];
        }
        if (!stall) {
            mesh.Indices.insert(mesh.Indices.end(), original.begin() + i, original.begin() + i + 3);
            continue;
        }
        moved = true;
        if (!gate) continue;
        const auto append = [&]() {
            const auto start = static_cast<uint32_t>(mesh.Vertices.size());
            for (const auto &v : face) mesh.Vertices.push_back(v);
            mesh.Indices.insert(mesh.Indices.end(), {start, start+1, start+2});
            if (mesh.Cull) mesh.Indices.insert(mesh.Indices.end(), {start, start+2, start+1});
        };
        append();
        // Seen end-on from the street, the original counter lacks one end
        // and two boards under the merchandise. Continue its own planks.
        if (wood && std::all_of(std::begin(face), std::end(face), [](const auto &v) {
                return v.Position[2] < 2312;
            })) {
            for (auto &v : face) {
                v.Position[2] = 4780.5728F - v.Position[2];
                v.Normal[2] = -v.Normal[2];
            }
            append();
        } else if (wood && std::all_of(std::begin(face), std::end(face), [](const auto &v) {
                return v.Position[2] < 2352 && v.Position[1] > 21;
            })) {
            for (int board = 0; board < 2; ++board) {
                for (auto &v : face) v.Position[2] += 39.5F;
                append();
            }
        }
    }
    if (frame && moved) AddMarketBench(mesh);
}

// The joined Entrance includes the castle and its approach, but omits the
// Market's wide native hillside. In the Market the game draws it itself.
static void AddRuinedMarketHill(std::vector<TownMesh> &entrance) {
    constexpr uint64_t hillside = 0x29A586D42DD8E8E0ULL;
    const auto *market = LoadTownScene(34);
    if (!market) return;
    for (const auto &mesh : *market) {
        if (mesh.Texture->Hash != hillside) continue;
        // This material is also used at the south gate. Copy only the
        // northern faces, preserving the path's original silhouette and UVs.
        TownMesh hill = mesh;
        hill.Indices.clear();
        for (size_t i = 0; i + 2 < mesh.Indices.size(); i += 3) {
            const auto first = mesh.Indices.begin() + i;
            if (std::all_of(first, first + 3, [&](uint32_t index) {
                    return mesh.Vertices[index].Position[2] < -2000.0F;
                }))
                hill.Indices.insert(hill.Indices.end(), first, first + 3);
        }
        if (!hill.Indices.empty()) entrance.push_back(std::move(hill));
    }
}

static void FinishRuinedEntrance(TownMesh &mesh) {
    const auto texture = mesh.Texture->Hash;
    // Discard only isolated parts of the square's old street facades
    // sticking through the entrance houses. Do not edit the square itself.
    const bool frame = texture == 0x04D7C03EE5E26B7EULL;
    const bool wall = texture == 0xD79FBE42E4913C67ULL;
    const bool trim = texture == 0x5D40D89FCD642F8CULL;
    const bool debris = texture == 0xD3EC489AD47F4E9BULL;
    if (!frame && !wall && !trim && !debris) return;
    size_t write = 0;
    for (size_t i = 0; i + 2 < mesh.Indices.size(); i += 3) {
        const auto inside = [&](float x0, float x1, float y0, float y1, float z0, float z1) {
            for (int j = 0; j < 3; ++j) {
                const auto &p = mesh.Vertices[mesh.Indices[i+j]].Position;
                if (p[0] < x0 || p[0] > x1 || p[1] < y0 || p[1] > y1 || p[2] < z0 || p[2] > z1) return false;
            }
            return true;
        };
        // The east ruin's side wall, cap, posts and torn panels are four
        // separate materials. Keep the cross-bracing across the square.
        if (inside(44, 83, -3, 175, 516, 1007) ||
            (wall && inside(69, 189, -1, 148, 999, 1001))) continue;
        if (frame && (inside(-88, -68, 198, 498, 595, 1004) ||
                      inside(-85, -70, -1, 310, 1030, 1046))) continue;
        if (trim && (inside(-77, -70, 199, 386, 599, 1001) ||
                     inside(12, 200, -33, 89, 1157, 1159))) continue;
        if (wall && (inside(71, 162, -1, 161, 1373, 1375) ||
                     inside(36, 161, 126, 343, 1310, 1550) ||
                     inside(-201, -46, 158, 381, 1541, 1702))) continue;
        for (int j = 0; j < 3; ++j) mesh.Indices[write++] = mesh.Indices[i+j];
    }
    mesh.Indices.resize(write);
}

void FinishMarketMesh(int scene, TownMesh &mesh) {
    if (scene == kTownOverrideScene + 29) FinishRuinedEntrance(mesh);
    if (scene == kTownOverrideScene + 27 || scene == kTownOverrideScene + 32)
        MoveBlueStall(mesh, scene == kTownOverrideScene + 27);
    const uint64_t texture = mesh.Texture->Hash;
    // The rear alley's washing and its ropes also appear in the joined Market
    // and Entrance. The night atlases have just the ropes. Reuse the original
    // lighting and UVs in the same draw so the pattern reverses from the south.
    const auto backs = [&](float left, float top, float right, float bottom) {
        const auto inside = [&](uint32_t index) {
            const auto &uv = mesh.Vertices[index].St;
            return uv[0] >= left && uv[0] <= right && uv[1] >= top && uv[1] <= bottom;
        };
        const size_t end = mesh.Indices.size();
        for (size_t i = 0; i + 2 < end; i += 3) {
            const auto a = mesh.Indices[i], b = mesh.Indices[i + 1], c = mesh.Indices[i + 2];
            if (inside(a) && inside(b) && inside(c)) mesh.Indices.insert(mesh.Indices.end(), {a, c, b});
        }
    };
    if (mesh.Cull != 0U) {
        const int host = scene - kTownOverrideScene;
        if (host == 30 || host == 27) {
            if (texture == 0x03DA38489FC4D153ULL) return backs(0.274F, 0.548F, 0.398F, 0.795F);
            if (texture == 0x097A33011BDF7F95ULL) return backs(0.429F, 0.555F, 0.461F, 0.570F);
        } else if (host == 32) {
            if (texture == 0xAC416D9298744B20ULL) return backs(0.548F, 0.540F, 0.795F, 0.664F);
            if (texture == 0xD1A38508B1109A8AULL) return backs(0.945F, 0.415F, 0.977F, 0.429F);
        } else if ((host == 31 || host == 28) && texture == 0x3DB90F41D77E4C3FULL) {
            return backs(0.585F, 0.555F, 0.618F, 0.570F);
        } else if (host == 33 && texture == 0x62811B7D5EFC3E93ULL) {
            return backs(0.804F, 0.415F, 0.836F, 0.429F);
        }
    }
    const bool pond = scene == kTownOverrideScene + 34 && texture == 0xD5FA69460E891DDDULL;
    const bool day = scene == kTownOverrideScene + 32 && texture == 0x468116AF0C1A6D97ULL;
    const bool night = scene == kTownOverrideScene + 33 && texture == 0x4B64293455001F2AULL;
    if (!pond && !day && !night) return;
    const size_t end = mesh.Indices.size();
    for (size_t i = 0; i + 2 < end; i += 3) {
        MeshVertex face[3];
        for (int k = 0; k < 3; ++k) face[k] = mesh.Vertices[mesh.Indices[i + k]];
        if (pond) {
            // The two west wall panels stop at the former waterline (52).
            // Repeat their brick course to just below the dry bed (37.61).
            bool panel = true, rim = true;
            for (const auto &v : face) {
                const float *p = v.Position;
                panel &= std::fabs(p[0] - 1182.1F) < 0.05F && p[2] >= -1761.0F && p[2] <= -1440.0F &&
                         (p[1] == 52.0F || p[1] == 72.0F) && v.Normal[0] == 127;
                rim &= std::fabs(p[2] + 1456.5F) < 0.05F && p[0] >= 1182.0F && p[0] <= 1727.0F &&
                       p[1] >= 53.0F && p[1] <= 67.0F;
            }
            if (!panel && !rim) continue;
            // Carry the adjoining coping down too, so the corner closes at oblique angles.
            for (auto &v : face)
                v.Position[1] = panel ? v.Position[1] - 20.0F : 53.0F + (v.Position[1] - 67.0F) * (16.0F / 14.0F);
        } else {
            // The fenced poplar, including the trunk and the reverse faces of the canopy.
            bool tree = true;
            for (const auto &v : face) {
                const float *p = v.Position;
                tree &= p[0] > 689.0F && p[0] < 889.0F && p[2] > -877.0F && p[2] < -659.0F;
            }
            if (!tree) continue;
            for (auto &v : face) {
                v.Position[0] = 633.0F + 1.77F * (v.Position[0] - 788.0F);
                v.Position[1] = 65.0F + 1.16F * v.Position[1];
                v.Position[2] = -2260.0F + 1.77F * (v.Position[2] + 752.6F);
            }
        }
        for (const auto &v : face) {
            mesh.Indices.push_back(static_cast<uint32_t>(mesh.Vertices.size()));
            mesh.Vertices.push_back(v);
        }
    }
}

#include "oot3d_vr_town_repairs.inc"

// The day, night and ruined Market's light, evened out on the joined files: one value where paving pieces meet, a floor
// under the darkest places, and by night the moon's colours on what the export left in the day's.
static void LightMarket(int scene, std::vector<TownMesh> &meshes) {
    const bool turned = scene == 30 || scene == 31;   // The Back Alley's files hold the town a quarter turn round
    const bool night = scene == 28 || scene == 31 || scene == 33, ruined = scene == 29 || scene == 34;
    const auto step = [](double v, double from, double to) {
        const double t = std::clamp((v - from) / (to - from), 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    };
    // 40 units a step: across, to the north, up
    const auto place = [&](const MeshVertex &v) {
        const double x = v.Position[0], y = v.Position[1], z = v.Position[2];
        return turned ? std::array<double, 3>{z / 40.0, (524.0 + x) / 40.0, y / 40.0} : std::array<double, 3>{x / 40.0, -z / 40.0, y / 40.0};
    };
    std::map<std::pair<int, int>, std::vector<MeshVertex *>> paving;
    for (auto &mesh : meshes) {
        if (mesh.Class == 1U) continue;
        for (auto &v : mesh.Vertices) {
            if (std::abs(static_cast<int>(v.Normal[1])) <= 114) continue;
            const auto [x, y, z] = place(v);
            if (z < 0.4 && x > -23.0 && x < 30.0 && y > -26.0 && y < 30.0)
                paving[{static_cast<int>(std::nearbyint(x * 4.0)), static_cast<int>(std::nearbyint(y * 4.0))}].push_back(&v);
        }
    }
    for (auto &[cell, corners] : paving) {
        double sum[3] = {};
        for (const auto *v : corners)
            for (int c = 0; c < 3; ++c) sum[c] += v->Colour[c];
        bool uneven = false;
        for (double &c : sum) c /= static_cast<double>(corners.size());
        for (const auto *v : corners)
            for (int c = 0; c < 3; ++c) uneven |= std::fabs(v->Colour[c] - sum[c]) > 0.02 * 255.0;
        if (!uneven) continue;
        for (auto *v : corners)
            for (int c = 0; c < 3; ++c) v->Colour[c] = static_cast<uint8_t>(std::nearbyint(sum[c]));
    }
    // The ruined town's outer wall: its usual brightness, to tell what has shading of its own
    constexpr uint64_t outerWall = 0xC9A67E864FA73B24ULL;
    double usual = 1.0;
    if (ruined) {
        const TownMesh *largest = nullptr;
        for (const auto &mesh : meshes)
            if (mesh.Texture->Hash == outerWall && mesh.Class != 1U && (!largest || mesh.Indices.size() > largest->Indices.size())) largest = &mesh;
        if (largest && !largest->Vertices.empty()) {
            std::vector<int> bright;
            for (const auto &v : largest->Vertices) bright.push_back(std::max({v.Colour[0], v.Colour[1], v.Colour[2]}));
            std::sort(bright.begin(), bright.end());
            const size_t n = bright.size();
            usual = (bright[(n - 1) / 2] + bright[n / 2]) / 510.0 * std::max({largest->Light[0], largest->Light[1], largest->Light[2]});
        }
    }
    const double floor = night ? 0.13 : ruined ? 0.14 : 0.22;
    const std::array<double, 3> floorColour = night    ? std::array<double, 3>{0.45, 0.6, 1.0}
                                              : ruined ? std::array<double, 3>{1.0, 0.72, 0.62}
                                                       : std::array<double, 3>{1.0, 0.96, 0.88};
    for (auto &mesh : meshes) {
        if (mesh.Class == 1U) continue;
        const uint64_t texture = mesh.Texture->Hash;
        for (auto &v : mesh.Vertices) {
            double c[3] = {v.Colour[0] / 255.0, v.Colour[1] / 255.0, v.Colour[2] / 255.0};
            if (std::max({c[0], c[1], c[2]}) < 0.012) continue;
            const auto tint = [&](double amount, double r, double g, double b) {
                c[0] *= 1.0 - amount * (1.0 - r), c[1] *= 1.0 - amount * (1.0 - g), c[2] *= 1.0 - amount * (1.0 - b);
            };
            const auto [x, y, z] = place(v);
            const bool inside = x > -23.5 && x < 44.0 && y > -24.0 && y < 28.0;
            if (night) {
                if (inside && texture == 0x5C56B1B36559200BULL) tint(1.0, 0.34, 0.40, 0.72);
                if (inside && texture == 0xC0FC00E170479C5CULL) tint(1.0, 0.45, 0.52, 0.78);
                if (inside) tint((1.0 - step(x, -15.0, -13.0)) * (1.0 - step(y, -13.0, -11.0)) * step(z, 2.5, 4.0), 0.42, 0.45, 0.70);
                if (std::fabs(x) < 45.0 && y < 45.0) tint(step(y, 26.0, 28.0), 0.60, 0.62, 0.85);
            } else if (ruined) {
                if (texture == outerWall) {
                    const double plain = std::max({c[0], c[1], c[2]}) * std::max({mesh.Light[0], mesh.Light[1], mesh.Light[2]});
                    tint(inside ? 1.0 : step(plain / usual, 0.7, 0.95), 0.50, 0.38, 0.36);
                }
                const double slope = std::abs(static_cast<int>(v.Normal[1])) / 127.0;
                if (inside)
                    tint(step(z, 3.2, 4.2) * step(slope, 0.25, 0.4) * (1.0 - step(slope, 0.93, 0.98)), 1.0 - 0.42, 1.0 - 0.42 * 0.92, 1.0 - 0.42 * 0.85);
            }
            const double share = step(x, -16.0, -14.0) * (1.0 - step(x, 40.0, 44.0)) * step(y, -24.0, -20.0) * (1.0 - step(y, 24.0, 28.0));
            if (share > 0.0) {
                const double light = std::max(std::max({c[0], c[1], c[2]}), 1.0e-3), least = floor * std::exp(-light / floor);
                const double lifted = std::sqrt(light * light + least * least);
                for (size_t k = 0; k < 3; ++k) {
                    const double colour = light < 0.05 ? floorColour[k] : c[k] / light;
                    c[k] = c[k] * (1.0 - share) + colour * lifted * share;
                }
            }
            for (size_t k = 0; k < 3; ++k) v.Colour[k] = static_cast<uint8_t>(std::nearbyint(std::clamp(c[k], 0.0, 1.0) * 255.0));
        }
    }
}

// The repair list's text, back to bytes: the reader of oot3d_vr_town_repairs.inc
class TownRepairReader {
  public:
    TownRepairReader(const char *text, unsigned size) : mBytes(Decode(text, size)), mOk(!mBytes.empty()) {}
    const std::vector<uint8_t> &Bytes() const { return mBytes; }
    bool Ok() const { return mOk; }
    uint32_t Number() {
        uint32_t value = 0U;
        for (unsigned shift = 0U; shift < 32U; shift += 7U) {
            if (mAt >= mBytes.size()) break;
            const uint8_t byte = mBytes[mAt++];
            value |= static_cast<uint32_t>(byte & 0x7FU) << shift;
            if (byte < 0x80U) return value;
        }
        mOk = false;
        return 0U;
    }
    int32_t Signed() {
        const uint32_t value = Number();
        return static_cast<int32_t>(value >> 1U) ^ -static_cast<int32_t>(value & 1U);
    }
    float Real() {
        float value = 0.0F;
        if (mAt + 4U > mBytes.size()) return mOk = false, value;
        std::memcpy(&value, mBytes.data() + mAt, 4U);
        mAt += 4U;
        return value;
    }

  private:
    static std::vector<uint8_t> Decode(const char *text, unsigned size) {
        std::vector<char> packed;
        uint32_t bits = 0U;
        int count = 0;
        for (const char *c = text; *c != '\0' && *c != '='; ++c) {
            const char v = *c;
            const uint32_t six = v >= 'A' && v <= 'Z' ? v - 'A' : v >= 'a' && v <= 'z' ? v - 'a' + 26 : v >= '0' && v <= '9' ? v - '0' + 52 : v == '+' ? 62 : 63;
            bits = bits << 6U | six;
            if ((count += 6) >= 8) packed.push_back(static_cast<char>(bits >> (count -= 8) & 0xFFU));
        }
        std::vector<uint8_t> bytes(size);
        const int got = stbi_zlib_decode_buffer(reinterpret_cast<char *>(bytes.data()), static_cast<int>(size), packed.data(), static_cast<int>(packed.size()));
        if (got != static_cast<int>(size)) bytes.clear();
        return bytes;
    }
    std::vector<uint8_t> mBytes;
    size_t mAt = 0U;
    bool mOk = false;
};

// The flower boxes' leaf pictures, one texture for both
static std::shared_ptr<TownTexture> TownLeafTexture(uint32_t address) {
    TownRepairReader picture(kTownLeafPicture, kTownLeafPictureSize);
    if (!picture.Ok()) return nullptr;
    auto texture = std::make_shared<TownTexture>();
    texture->Hash = texture->BaseHash = 0x4F51544F574E4C46ULL;
    texture->Address = address;
    texture->Bytes = std::make_shared<std::vector<uint8_t>>(picture.Bytes());
    auto &s = texture->State;
    s.Enabled = true;
    s.Width = 256U, s.Height = 128U;
    s.WrapS = s.WrapT = 2U;
    s.MinLinear = s.MagLinear = true;
    s.PhysicalAddress = address;
    return texture;
}

// The joined Market repaired: bare walls get their timbers and windows, half houses their other half, open barrels and
// crates their backs, and what is left of older pieces goes. The list numbers the triangles of the file as
// FinishMarketMesh leaves it, one mesh after another. A file with other counts is not the one the list was made for and
// stays as it is. leaves: the leaf pictures' texture, asked for where there are flower boxes
template <typename Leaves> static void RepairMarket(int scene, std::vector<TownMesh> &meshes, const Leaves &leaves) {
    if (scene == 29 || scene == 34) return LightMarket(scene, meshes);
    if (scene < 27 || scene > 33) return;
    TownRepairReader list(kTownRepairList, kTownRepairListSize);
    size_t vertices = 0U;
    std::vector<uint32_t> first;   // Each mesh's first triangle
    uint32_t triangles = 0U;
    for (const auto &mesh : meshes) first.push_back(triangles), triangles += static_cast<uint32_t>(mesh.Indices.size() / 3U), vertices += mesh.Vertices.size();
    const auto meshOf = [&](uint32_t triangle) { return static_cast<size_t>(std::upper_bound(first.begin(), first.end(), triangle) - first.begin()) - 1U; };
    struct Turn {
        float Place[3][4], Normal[3][3];
    };
    struct Shape {
        bool Leaf = false;
        std::vector<MeshVertex> Vertices;
        std::vector<uint32_t> Indices;
    };
    // A corner is kept once a mesh
    std::map<std::pair<size_t, std::array<uint8_t, 27>>, uint32_t> known;
    const auto add = [&](size_t mesh, const MeshVertex &v) {
        std::array<uint8_t, 27> key;
        std::memcpy(key.data(), v.Position, 12U), std::memcpy(key.data() + 12U, v.Normal, 3U);
        std::memcpy(key.data() + 15U, v.Colour, 4U), std::memcpy(key.data() + 19U, v.St, 8U);
        auto &all = meshes[mesh].Vertices;
        const auto [at, fresh] = known.try_emplace({mesh, key}, static_cast<uint32_t>(all.size()));
        if (fresh) all.push_back(v);
        return at->second;
    };
    const auto shade = [](uint8_t &colour, int32_t by) { colour = static_cast<uint8_t>(std::clamp(static_cast<int32_t>(colour) + by, 0, 255)); };
    for (uint32_t sets = list.Number(); sets > 0U && list.Ok(); --sets) {
        std::vector<Turn> turns(list.Number());
        for (auto &turn : turns) {
            for (auto &row : turn.Place)
                for (float &v : row) v = list.Real();
            for (auto &row : turn.Normal)
                for (float &v : row) v = list.Real();
        }
        std::vector<Shape> shapes(list.Number());
        for (auto &shape : shapes) {
            shape.Leaf = list.Number() != 0U;
            shape.Vertices.resize(list.Number());
            shape.Indices.resize(list.Number());
            for (int part = 0; part < 8; ++part) {
                int32_t value = 0;
                for (auto &v : shape.Vertices) {
                    value += list.Signed();
                    if (part < 3) v.Position[part] = static_cast<float>(value) / 64.0F;
                    else if (part < 6) v.Normal[part - 3] = static_cast<int8_t>(value);
                    else v.St[part - 6] = static_cast<float>(value) / 65536.0F;
                    v.Colour[3] = 255U;
                }
            }
            uint32_t high = 0U;
            for (auto &index : shape.Indices) {
                index = high - list.Number();
                if (index >= shape.Vertices.size()) return;
                high = std::max(high, index + 1U);
            }
        }
        for (uint32_t scenes = list.Number(); scenes > 0U && list.Ok(); --scenes) {
            const bool wanted = static_cast<int>(list.Number()) == scene;
            const bool same = (list.Number() == meshes.size()) & (list.Number() == triangles) & (list.Number() == vertices);
            if (wanted && !same) {
                std::fprintf(stderr, "TRIAEVUM_VR town: scene %d is not the file its repairs were made for: left as it is\n", scene);
                return;
            }
            if (wanted) LightMarket(scene, meshes);
            // Drawn once more, turned round or elsewhere, some lit otherwise
            struct Copy {
                uint32_t Turn, Triangle, Way;
            };
            std::vector<Copy> copies(list.Number());
            uint32_t turn = 0U;
            int32_t triangle = 0;
            for (auto &copy : copies) {
                if (const uint32_t next = list.Number(); next != 0U) turn += next, triangle = 0;
                triangle += list.Signed();
                copy = {turn, static_cast<uint32_t>(triangle), list.Number()};
            }
            for (const auto &copy : copies) {
                std::array<int32_t, 9> by{};
                if (copy.Way & 1U)
                    for (auto &v : by) v = list.Signed();
                if (!wanted) continue;
                if (copy.Triangle >= triangles || copy.Turn >= turns.size()) return;
                const size_t mesh = meshOf(copy.Triangle);
                const auto &how = turns[copy.Turn];
                const uint32_t start = (copy.Way >> 1U) % 3U, step = (copy.Way >> 1U) >= 3U ? 2U : 1U;
                for (uint32_t k = 0U; k < 3U; ++k) {
                    const MeshVertex from = meshes[mesh].Vertices[meshes[mesh].Indices[(copy.Triangle - first[mesh]) * 3U + (start + step * k) % 3U]];
                    MeshVertex v = from;
                    for (int a = 0; a < 3; ++a) {
                        const auto &p = how.Place[a];
                        const auto &n = how.Normal[a];
                        v.Position[a] = p[0] * from.Position[0] + p[1] * from.Position[1] + p[2] * from.Position[2] + p[3];
                        v.Normal[a] = static_cast<int8_t>(std::clamp(std::lround(n[0] * from.Normal[0] + n[1] * from.Normal[1] + n[2] * from.Normal[2]), -127L, 127L));
                        shade(v.Colour[a], by[k * 3U + static_cast<uint32_t>(a)]);
                    }
                    meshes[mesh].Indices.push_back(add(mesh, v));
                }
            }
            // The shapes made for this port, on their pictures' places in the joined sheets
            for (const auto &shape : shapes) {
                size_t mesh = list.Number();
                float place[4];
                for (float &v : place) v = list.Real();
                std::vector<std::array<uint8_t, 3>> colours(shape.Vertices.size());
                for (size_t c = 0; c < 3; ++c) {
                    int32_t value = 0;
                    for (auto &colour : colours) value += list.Signed(), colour[c] = static_cast<uint8_t>(value);
                }
                if (!wanted) continue;
                if (mesh >= first.size()) return;
                if (shape.Leaf) {
                    TownMesh own;
                    own.Texture = leaves();
                    if (own.Texture == nullptr) continue;
                    own.FragmentKey = meshes[mesh].FragmentKey, own.Cull = meshes[mesh].Cull, own.Class = meshes[mesh].Class;
                    std::copy(std::begin(meshes[mesh].Light), std::end(meshes[mesh].Light), std::begin(own.Light));
                    mesh = meshes.size();
                    meshes.push_back(std::move(own));
                }
                std::vector<uint32_t> number;
                for (size_t i = 0; i < shape.Vertices.size(); ++i) {
                    MeshVertex v = shape.Vertices[i];
                    v.St[0] = place[0] + v.St[0] * place[2], v.St[1] = place[1] + v.St[1] * place[3];
                    std::copy(colours[i].begin(), colours[i].end(), v.Colour);
                    number.push_back(add(mesh, v));
                }
                for (const uint32_t index : shape.Indices) meshes[mesh].Indices.push_back(number[index]);
            }
            // Moved (1), lit otherwise (2), on another part of its picture (4)
            std::vector<std::pair<uint32_t, uint32_t>> changes(list.Number());
            uint32_t at = 0U;
            for (auto &[number, what] : changes) {
                const uint32_t next = list.Number();
                at += next >> 3U;
                number = at, what = next & 7U;
            }
            std::vector<std::array<MeshVertex, 3>> corners(changes.size());
            for (size_t i = 0; i < changes.size() && wanted; ++i) {
                if (changes[i].first >= triangles) return;
                const auto &mesh = meshes[meshOf(changes[i].first)];
                for (size_t k = 0; k < 3; ++k) corners[i][k] = mesh.Vertices[mesh.Indices[(changes[i].first - first[meshOf(changes[i].first)]) * 3U + k]];
            }
            for (uint32_t what = 1U; what <= 4U; what *= 2U)
                for (size_t i = 0; i < changes.size(); ++i) {
                    if ((changes[i].second & what) == 0U) continue;
                    for (auto &v : corners[i])
                        for (size_t a = 0; a < (what == 4U ? 2U : 3U); ++a) {
                            const int32_t by = list.Signed();
                            if (what == 1U) v.Position[a] += static_cast<float>(by) / 64.0F;
                            else if (what == 2U) shade(v.Colour[a], by);
                            else v.St[a] += static_cast<float>(by) / 65536.0F;
                        }
                }
            for (size_t i = 0; i < changes.size() && wanted; ++i) {
                const size_t mesh = meshOf(changes[i].first);
                for (size_t k = 0; k < 3; ++k) meshes[mesh].Indices[(changes[i].first - first[mesh]) * 3U + k] = add(mesh, corners[i][k]);
            }
            // Taken out
            std::vector<std::vector<uint32_t>> gone(first.size());
            at = 0U;
            for (uint32_t left = list.Number(); left > 0U; --left) {
                at += list.Number();
                if (wanted && at < triangles) gone[meshOf(at)].push_back(at - first[meshOf(at)]);
            }
            if (!wanted) continue;
            for (size_t m = 0; m < gone.size(); ++m) {
                auto &indices = meshes[m].Indices;
                size_t write = 0U, next = 0U;
                for (size_t i = 0; i + 2U < indices.size(); i += 3U) {
                    if (next < gone[m].size() && gone[m][next] == i / 3U) {
                        ++next;
                        continue;
                    }
                    for (size_t k = 0; k < 3; ++k) indices[write++] = indices[i + k];
                }
                indices.resize(write);
            }
            return;
        }
    }
}

const std::vector<TownMesh> *LoadTownScene(int scene) {
    struct Loaded {
        bool Tried = false, Have = false;
        std::vector<TownMesh> Meshes;
    };
    static std::unordered_map<int, Loaded> scenes;
    static uint32_t nextAddress = 0x80000000U;
    static std::unordered_map<uint64_t, std::shared_ptr<TownTexture>> shared;   // One texture in several scenes: once
    auto &loaded = scenes[scene];
    if (loaded.Tried) return loaded.Have ? &loaded.Meshes : nullptr;
    loaded.Tried = true;
    const auto damaged = [&]() -> const std::vector<TownMesh> * {
        loaded.Meshes.clear();
        std::fprintf(stderr, "TRIAEVUM_VR town: scene %d's meshes (%s) are cut short or damaged: its neighbours draw without it\n", scene,
                     TownScenePath(scene).c_str());
        return nullptr;
    };
    std::ifstream in(TownScenePath(scene), std::ios::binary);
    uint32_t magic = 0U, textureCount = 0U, meshCount = 0U;
    int32_t fileScene = -1;
    if (!in || !Get(in, &magic) || magic != kTownFileMagic || !Get(in, &fileScene) || !Get(in, &textureCount) ||
        textureCount > 4096U) {
        std::fprintf(stderr, "TRIAEVUM_VR town: no meshes of scene %d (%s): its neighbours draw without it\n", scene,
                     TownScenePath(scene).c_str());
        return nullptr;
    }
    std::vector<std::shared_ptr<TownTexture>> textures;
    // An edited area's textures are joined in sheets on the Quest and are the game's own on the PC, none of them over
    // 256 pixels. The PC's meshes have FinishMarketMesh's work in them already.
    bool joined = false;
    for (uint32_t i = 0; i < textureCount; ++i) {
        auto texture = std::make_shared<TownTexture>();
        auto &s = texture->State;
        uint8_t minLinear = 0U, magLinear = 0U, mipLinear = 0U;
        uint32_t size = 0U;
        if (!Get(in, &texture->Hash) || !Get(in, &texture->BaseHash) || !Get(in, &s.Width) || !Get(in, &s.Height) ||
            !Get(in, &s.Format) || !Get(in, &s.Type) || !Get(in, &s.WrapS) || !Get(in, &s.WrapT) || !Get(in, &minLinear) ||
            !Get(in, &magLinear) || !Get(in, &mipLinear) || !Get(in, &s.LodBiasRaw) || !Get(in, &s.MinMipLevel) ||
            !Get(in, &s.MaxMipLevel) || !Get(in, &size) || size > 16U * 1024U * 1024U)
            return damaged();
        auto bytes = std::make_shared<std::vector<uint8_t>>(size);
        if (!in.read(reinterpret_cast<char *>(bytes->data()), static_cast<std::streamsize>(size))) return damaged();
        s.Enabled = true;
        joined = joined || s.Width > 256U || s.Height > 256U;
        s.MinLinear = minLinear != 0U, s.MagLinear = magLinear != 0U, s.MipLinear = mipLinear != 0U;
        auto &known = shared[texture->Hash];
        if (known == nullptr) {
            texture->Bytes = std::move(bytes);
            texture->Address = nextAddress;
            nextAddress += 0x00080000U;
            s.PhysicalAddress = texture->Address;
            known = texture;
        }
        textures.push_back(known);
    }
    if (!Get(in, &meshCount) || meshCount > 4096U || fileScene != scene) return damaged();
    size_t triangles = 0U;
    for (uint32_t i = 0; i < meshCount; ++i) {
        TownMesh mesh;
        uint32_t texture = 0U, vertices = 0U, indices = 0U;
        if (!Get(in, &texture) || texture >= textures.size() || !Get(in, &mesh.FragmentKey) || !Get(in, &mesh.Cull) ||
            !Get(in, &mesh.Class) || !Get(in, &mesh.Light) || !Get(in, &vertices) || !Get(in, &indices) ||
            vertices > 1000000U || indices > 6000000U)
            return damaged();
        mesh.Texture = textures[texture];
        mesh.Vertices.resize(vertices);
        mesh.Indices.resize(indices);
        if (!in.read(reinterpret_cast<char *>(mesh.Vertices.data()), static_cast<std::streamsize>(vertices * sizeof(MeshVertex))) ||
            !in.read(reinterpret_cast<char *>(mesh.Indices.data()), static_cast<std::streamsize>(indices * sizeof(uint32_t))))
            return damaged();
        for (const uint32_t index : mesh.Indices)
            if (index >= vertices) return damaged();
        if (joined) FinishMarketMesh(scene, mesh);
        triangles += mesh.Indices.size() / 3U;
        loaded.Meshes.push_back(std::move(mesh));
    }
    if (joined && kMarketMoves) {
        RepairMarket(scene - kTownOverrideScene, loaded.Meshes, [&] {
            static std::shared_ptr<TownTexture> leaves;
            if (leaves == nullptr && (leaves = TownLeafTexture(nextAddress)) != nullptr) nextAddress += 0x00080000U;
            return leaves;
        });
        triangles = 0U;
        for (const auto &mesh : loaded.Meshes) triangles += mesh.Indices.size() / 3U;
    }
    if (scene == kTownOverrideScene + 29) {
        const auto count = loaded.Meshes.size();
        AddRuinedMarketHill(loaded.Meshes);
        for (size_t i = count; i < loaded.Meshes.size(); ++i)
            triangles += loaded.Meshes[i].Indices.size() / 3U;
    }
    loaded.Have = true;
    std::fprintf(stderr, "TRIAEVUM_VR town: scene %d's meshes read (%zu, %zu triangles, %u textures)\n", scene,
                 loaded.Meshes.size(), triangles, textureCount);
    return &loaded.Meshes;
}

// (BackdropShape: a picture laid on its land, the land read here)
const BackdropShape *ShapeFor(const TownBackdrop &backdrop, uint16_t width, uint16_t height) {
    static std::map<const TownBackdrop *, BackdropShape> shapes;
    auto &shape = shapes[&backdrop];
    if (shape.Tried) return shape.Have ? &shape : nullptr;
    shape.Tried = true;
    const std::vector<TownMesh> *meshes = LoadTownScene(backdrop.ShapeScene);
    if (meshes == nullptr || width < 16U || height < 16U) return nullptr;
    const auto started = std::chrono::steady_clock::now();
    const auto cross = [](const Vec &a, const Vec &b) {
        return Vec{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    };
    const auto minus = [](const Vec &a, const Vec &b) { return Vec{a[0] - b[0], a[1] - b[1], a[2] - b[2]}; };
    // (its triangles in this world; the haze sheet round its world, out to 28800, left out)
    struct Triangle {
        Vec A, B, C;
    };
    std::vector<Triangle> triangles;
    for (const auto &mesh : *meshes)
        for (size_t i = 0; i + 2U < mesh.Indices.size(); i += 3U) {
            Triangle t;
            Vec *corners[3] = {&t.A, &t.B, &t.C};
            bool skip = false;
            for (size_t k = 0; k < 3U && !skip; ++k) {
                const uint32_t at = mesh.Indices[i + k];
                if (at >= mesh.Vertices.size()) {
                    skip = true;
                    break;
                }
                const float *p = mesh.Vertices[at].Position;
                if (std::fabs(p[0]) > 28000.0F || std::fabs(p[2]) > 28000.0F) skip = true;
                *corners[k] = {p[0], p[1], p[2] + backdrop.ShapeShiftZ};
            }
            if (!skip) triangles.push_back(t);
        }
    const Vec forward{std::sin(backdrop.Yaw), 0.0F, std::cos(backdrop.Yaw)};
    const Vec right{-std::cos(backdrop.Yaw), 0.0F, std::sin(backdrop.Yaw)};
    shape.StepU = 8.0F / width, shape.StepV = 8.0F / height;
    shape.Columns = static_cast<size_t>(std::ceil((shape.U1 - shape.U0) / shape.StepU)) + 1U;
    shape.Rows = height / 8U + 1U;
    shape.Along.assign(shape.Columns * shape.Rows, 0.0F);
    std::vector<const Triangle *> slice;
    size_t hits = 0U;
    for (size_t c = 0; c < shape.Columns; ++c) {
        const float u = shape.U0 + shape.StepU * static_cast<float>(c);
        const float tx = backdrop.Left + (backdrop.Right - backdrop.Left) * u;
        const Vec level{forward[0] + tx * right[0], 0.0F, forward[2] + tx * right[2]};
        const Vec side{level[2], 0.0F, -level[0]};   // (the column's upright plane through the eye)
        slice.clear();
        for (const auto &t : triangles) {
            const float a = Dot(minus(t.A, backdrop.Eye), side), b = Dot(minus(t.B, backdrop.Eye), side),
                        d = Dot(minus(t.C, backdrop.Eye), side);
            if ((a > 0.0F && b > 0.0F && d > 0.0F) || (a < 0.0F && b < 0.0F && d < 0.0F)) continue;
            if (Dot(minus(t.A, backdrop.Eye), level) <= 0.0F && Dot(minus(t.B, backdrop.Eye), level) <= 0.0F &&
                Dot(minus(t.C, backdrop.Eye), level) <= 0.0F)
                continue;
            slice.push_back(&t);
        }
        for (size_t r = 0; r < shape.Rows; ++r) {
            const float v = shape.StepV * static_cast<float>(r);
            const float ty = backdrop.Up - (backdrop.Up - backdrop.Down) * v;
            const Vec d{level[0], ty, level[2]};
            const float length = std::sqrt(Dot(d, d));
            float best = -1.0F;
            for (const Triangle *t : slice) {   // (Moller-Trumbore, either side)
                const Vec e1 = minus(t->B, t->A), e2 = minus(t->C, t->A);
                const Vec p = cross(d, e2);
                const float det = Dot(e1, p);
                if (std::fabs(det) < 1.0e-9F) continue;
                const float inv = 1.0F / det;
                const Vec s = minus(backdrop.Eye, t->A);
                const float a = Dot(s, p) * inv;
                if (a < 0.0F || a > 1.0F) continue;
                const Vec q = cross(s, e1);
                const float b = Dot(d, q) * inv;
                if (b < 0.0F || a + b > 1.0F) continue;
                const float k = Dot(e2, q) * inv;
                if (k > kShapeNearest / length && (best < 0.0F || k < best)) best = k;
            }
            if (best >= 0.0F) ++hits;
            shape.Along[r * shape.Columns + c] = best >= 0.0F ? std::min(best, kShapeFarthest / length) : -1.0F;
        }
        // (where the sight line meets nothing - the sky over the land - the land's top just below it: the
        // skyline's columns not pulled back to the farthest by the points above them)
        float below = -1.0F;
        for (size_t r = shape.Rows; r-- > 0U;) {
            float &along = shape.Along[r * shape.Columns + c];
            if (along >= 0.0F) below = along;
            else along = below;
        }
        for (size_t r = 0; r < shape.Rows; ++r) {   // (none below: the farthest)
            float &along = shape.Along[r * shape.Columns + c];
            if (along < 0.0F) {
                const float ty = backdrop.Up - (backdrop.Up - backdrop.Down) * shape.StepV * static_cast<float>(r);
                along = kShapeFarthest / std::sqrt(Dot(level, level) + ty * ty);
            }
        }
    }
    // (a thing a column or two wide - a post, a trunk - where the rest of the picture's object stands further off: each
    // row's points given the middle of five side by side, or the object drawn split, part of it at that thing's depth)
    {
        std::vector<float> row(shape.Columns);
        for (size_t r = 0; r < shape.Rows; ++r) {
            float *line = &shape.Along[r * shape.Columns];
            std::copy(line, line + shape.Columns, row.begin());
            for (size_t c = 2; c + 2U < shape.Columns; ++c) {
                std::array<float, 5> five{row[c - 2U], row[c - 1U], row[c], row[c + 1U], row[c + 2U]};
                std::nth_element(five.begin(), five.begin() + 2, five.end());
                line[c] = five[2];
            }
        }
    }
    shape.Have = true;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    std::fprintf(stderr, "TRIAEVUM_VR town: backdrop %s laid on scene %d's land (%zu triangles, %zux%zu points, %zu met it) in %.0f ms\n",
                 backdrop.Picture, backdrop.ShapeScene, triangles.size(), shape.Columns, shape.Rows, hits, ms);
    return &shape;
}


// A neighbour drawn in a scene: where it stands there (a quarter turn about y, then a move:
// host = R(Turn) * neighbour + Move; R(1): (x, z) -> (-z, x), R(2): (-x, -z), R(3): (z, -x)), which of
// its triangles are drawn (their middles inside a Keep box, x0 x1 z0 z1 in the host's frame: past the
// host's own edge), and which of the host's own are not (wholly inside a Hide box: its stand-ins)
// One more place a link's neighbour stands in the host (its turn, move and Keep boxes, as the link's)
struct TownPlace {
    int Turn = 0;
    float Move[3] = {};
    std::vector<std::array<float, 4>> Keep;
};

struct TownLink {
    int Host = -1, Neighbour = -1, Turn = 0;
    float Move[3] = {};
    std::vector<std::array<float, 4>> Keep, Hide;
    bool Ground = false;       // not a neighbour: the scene's own land (GroundMeshes), over the Keep boxes
    float GroundY = -3.0F;
    bool Mirror = false;       // the neighbour turned about its plane z = MirrorZ before its turn and move: its other side
    float MirrorZ = 0.0F;
    bool Missing = false;      // ... less every triangle the neighbour itself has there (a half built model's other half)
    bool Walls = false;        // none of its level ground (the host's own lies there)
    float YMin = -1.0e9F;      // nothing of it below this height (cut there)
    bool Fill = false;         // not a neighbour: one upright wall made (FillMeshes), from FillFrom to FillTo
    float FillFrom[2] = {}, FillTo[2] = {};   // x z; it faces the right of that way
    float FillY[2] = {};                      // its foot and its top
    float FillTopTo = 0.0F;                   // ... its top at FillTo (a wall under a roof's slope)
    float FillLike[3] = {};    // ... looking as the neighbour's own wall nearest this point (in its frame)
    float Tint[3] = {1.0F, 1.0F, 1.0F};   // its colours times these (a host that darkens its night otherwise)
    std::vector<TownPlace> Places;   // more than one place: the neighbour drawn in each, all as the same pieces
    float HideYMin = -1.0e9F;        // its Hide boxes leave out only triangles wholly above this (not the street under them)
    bool Override = false;           // the area as edited in Blender (scene kTownOverrideScene + host): drawn whole, as it is
    bool Wide = false;               // meshes wider than 6000 kept too (open land: cut to the Keep boxes)
    size_t KeepPlainFrom = SIZE_MAX; // its Keep boxes from this one on take only plain meshes (solid: no alpha test, no blend)
};

// Tests: TRIAEVUM_VR_TOWN_DRAFT=<file> - a layout of town pieces read from a file in place of the
// built-in one: a line each, in the Market's frame (the Entrance's too; the Temple's front is that less
// 520.1, 0, -130.5), for the day's scenes - the night's and the ruined town's take the same:
//   house <scene> <x0> <x1> <z0> <z1> <turn> <x> <z>   a scene's own building (its box) copied whole,
//                                                       turned (quarters, as TownLink) and centred there
//   wall <scene> <lx> <ly> <lz> <ax> <az> <bx> <bz> <foot> <top>   an upright wall from a to b (facing
//                                                       its right) made as that scene's wall nearest l
// Each is drawn by the Market, the Entrance and the Temple's front (whichever is the scene).
// The town filled out: every empty block given full houses - copies of the Market Entrance's two (each
// copy's own meshes, as that area draws them, by day, night and ruined), the gate street's and north
// road's single facades replaced by them, the town wall behind, the Temple area's long building shown
// from the Market and carried to the pot shop. Every street is closed by houses, and the market is seen
// from the Temple.
// TRIAEVUM_VR_TOWN_DRAFT=<file> reads another layout instead; TRIAEVUM_VR_TOWN_FILLED=0 none.
const char *const kTownFilled = R"TOWN(
# Draft town pieces v3 (TRIAEVUM_VR_TOWN_DRAFT). Market frame. Real buildings only, set so each street gap shows a house.
#   L = the Entrance's west house: scene 27 box -600 -180 1820 2260, front faces +x (420 x 440)
#   R = the Entrance's east house: scene 27 box 70 545 1845 2260, front faces -x (475 x 415)
# North road: its two flat card fronts hidden, full houses fronting the road, a back row behind the west side
# (all of them above the ground: roofs, chimneys and posts included - left alone they floated)
hide -240 240 -1860 -1170
house 27 -600 -180 1820 2260 0 -270 -1415
house 27 -600 -180 1820 2260 0 -690 -1415
house 27 -600 -180 1820 2260 0 -690 -1855
house 27 70 545 1845 2260 0 297 -1452
house 27 70 545 1845 2260 0 297 -1867
# Street from the gate: its fronts were single facades with roofs and nothing behind (edge-on cards from
# the side) - hidden, full houses fronting the street on the same lines (west x -65, east x 70), a back row behind
hide -340 -62 900 1850
hide 62 460 1015 1850
house 27 -600 -180 1820 2260 0 -275 1130
house 27 -600 -180 1820 2260 0 -275 1570
house 27 70 545 1845 2260 0 308 1222
house 27 70 545 1845 2260 0 308 1637
house 27 -600 -180 1820 2260 0 -695 1410
house 27 -600 -180 1820 2260 0 -800 1850
house 27 70 545 1845 2260 0 782 1217
house 27 70 545 1845 2260 0 782 1637
# East of the square: the block filled out to the town wall
house 27 70 545 1845 2260 0 1337 657
house 27 70 545 1845 2260 0 1337 1072
house 27 70 545 1845 2260 0 1337 1487
house 27 70 545 1845 2260 0 1600 230
# The Temple road's south side: the Temple area's own railing, plinth and long building there, drawn by the Market too
show 35 800 1950 -470 -240
# ... and that long building carried on west along the road to the pot shop (its wall and roof only: x 528..938
# of it, its west end closed by a wall as its front); the pot shop's own north side is made in code
house 35 528 938 -285 -115 0 845 -331 market
wall 35 700 60 -269 640 -412 640 -283 -3 127 market
# The town wall (the Entrance yard wall's stone, its height), behind the rows; open where the north road leaves
wall 27 -900 250 2500 -2200 -2080 -190 -2080 -3 300
wall 27 -900 250 2500 190 -2080 940 -2080 -3 300
wall 27 -900 250 2500 -2200 -2080 -2200 2150 -3 300
wall 27 -900 250 2500 -2200 2150 -896 2150 -3 300
wall 27 -900 250 2500 -896 2150 -896 2254 -3 300
wall 27 -900 250 2500 1880 2700 1880 -150 -3 300
wall 27 -900 250 2500 1500 2700 1880 2700 -3 300
# The Temple square's west edge, over the Market: a wall like the brick outer wall, ending in a pillar where the
# stairs start - just outside its flower bed (Temple x 598), from
# its north wall to the stairs' north wall, a pillar there (the Entrance's stone; at night in the Temple tinted as
# the Temple's own night - its walls darkened in their colours, the Entrance's by its light)
wall 27 -900 250 2500 1118 -1890 1118 -712 -4 185
wall 27 -900 250 2500 1093 -712 1143 -712 -4 225
wall 27 -900 250 2500 1143 -712 1143 -662 -4 225
wall 27 -900 250 2500 1143 -662 1093 -662 -4 225
wall 27 -900 250 2500 1093 -662 1093 -712 -4 225
# (the precinct's own south wall, seen from the Market - the Temple's front has it)
wall 35 3150 200 -1500 1230 -150 1880 -150 -3 300 market
)TOWN";

void AddDraftLinks(std::vector<TownLink> &out, std::istream &in, const char *path) {
    struct Town {
        int Entrance, Market, Temple;
    };
    const Town towns[3] = {{27, 32, 35}, {28, 33, 36}, {29, 34, 37}};
    const float templeOffset[3] = {520.1F, 0.0F, -130.5F};
    // A day scene's place in the town: which, and its frame's offset from the Market's
    const auto role = [&](int scene, int town) {
        if (scene == 27) return towns[town].Entrance;
        if (scene == 35) return towns[town].Temple;
        return towns[town].Market;
    };
    const auto turned = [](int turn, float x, float z, float out2[2]) {
        switch (turn & 3) {
        case 1: out2[0] = -z, out2[1] = x; break;
        case 2: out2[0] = -x, out2[1] = -z; break;
        case 3: out2[0] = z, out2[1] = -x; break;
        default: out2[0] = x, out2[1] = z; break;
        }
    };
    std::string line;
    size_t houses = 0, walls = 0;
    std::map<std::tuple<int, int, float, float, float, float>, size_t> draftLinks;
    while (std::getline(in, line)) {
        char kind[16] = {};
        if (std::sscanf(line.c_str(), "%15s", kind) != 1 || kind[0] == '#') continue;
        // A line ending "market", "entrance" or "temple": drawn by that area only
        const auto ends = [&](const char *word) {
            const size_t at = line.find_last_not_of(" \t\r\n");
            const size_t n = std::strlen(word);
            return at != std::string::npos && at + 1U >= n && line.compare(at + 1U - n, n, word) == 0;
        };
        const int only = ends("market") ? 1 : ends("entrance") ? 2 : ends("temple") ? 3 : 0;
        const auto wanted = [&](int town, int host) {
            return only == 0 || (only == 1 && host == towns[town].Market) || (only == 2 && host == towns[town].Entrance) ||
                   (only == 3 && host == towns[town].Temple);
        };
        if (std::strcmp(kind, "house") == 0) {
            int scene = 0, turn = 0;
            float x0 = 0, x1 = 0, z0 = 0, z1 = 0, x = 0, z = 0;
            if (std::sscanf(line.c_str(), "%*s %d %f %f %f %f %d %f %f", &scene, &x0, &x1, &z0, &z1, &turn, &x, &z) != 8) continue;
            float centre[2];
            turned(turn, (x0 + x1) * 0.5F, (z0 + z1) * 0.5F, centre);
            const bool across = (turn & 1) != 0;
            const float halfX = (across ? z1 - z0 : x1 - x0) * 0.5F + 4.0F, halfZ = (across ? x1 - x0 : z1 - z0) * 0.5F + 4.0F;
            for (int town = 0; town < 3; ++town)
                for (const int host : {towns[town].Market, towns[town].Entrance, towns[town].Temple}) {
                    if (!wanted(town, host)) continue;
                    const float hostOff = host == towns[town].Temple ? 1.0F : 0.0F;
                    // All copies of one building in one host: one link, its copies its places - the same
                    // pieces, not a set each: a scene has room for so many
                    const auto key = std::make_tuple(host, role(scene, town), x0, x1, z0, z1);
                    auto found = draftLinks.find(key);
                    if (found == draftLinks.end()) {
                        TownLink link;
                        link.Host = host, link.Neighbour = role(scene, town);
                        link.YMin = 1.0F;
                        out.push_back(link);
                        found = draftLinks.emplace(key, out.size() - 1U).first;
                    }
                    TownPlace where;
                    where.Turn = turn;
                    // The source in its own frame: the move puts its box's middle on the place, in the host's frame
                    where.Move[0] = x - centre[0] - hostOff * templeOffset[0];
                    where.Move[2] = z - centre[1] - hostOff * templeOffset[2];
                    const float hx = x - hostOff * templeOffset[0], hz = z - hostOff * templeOffset[2];
                    where.Keep = {{hx - halfX, hx + halfX, hz - halfZ, hz + halfZ}};
                    out[found->second].Places.push_back(where);
                }
            ++houses;
        } else if (std::strcmp(kind, "hide") == 0) {
            // hide <x0> <x1> <z0> <z1>: the Market's own triangles there above the ground left out (its stand-ins)
            float box[4] = {};
            if (std::sscanf(line.c_str(), "%*s %f %f %f %f", &box[0], &box[1], &box[2], &box[3]) != 4) continue;
            for (int town = 0; town < 3; ++town) {
                TownLink link;
                link.Host = link.Neighbour = towns[town].Market;
                link.Hide = {{box[0], box[1], box[2], box[3]}};
                link.HideYMin = 2.0F;
                out.push_back(link);
            }
        } else if (std::strcmp(kind, "show") == 0) {
            // show <scene> <x0> <x1> <z0> <z1>: more of a neighbour drawn by the Market, where it stands
            int scene = 0;
            float box[4] = {};
            if (std::sscanf(line.c_str(), "%*s %d %f %f %f %f", &scene, &box[0], &box[1], &box[2], &box[3]) != 5) continue;
            for (int town = 0; town < 3; ++town) {
                TownLink link;
                link.Host = towns[town].Market, link.Neighbour = role(scene, town);
                if (scene == 35) std::copy(templeOffset, templeOffset + 3, link.Move);
                link.Keep = {{box[0], box[1], box[2], box[3]}};
                out.push_back(link);
            }
        } else if (std::strcmp(kind, "wall") == 0) {
            int scene = 0;
            float l[3] = {}, a[2] = {}, b[2] = {}, foot = 0, top = 0;
            if (std::sscanf(line.c_str(), "%*s %d %f %f %f %f %f %f %f %f %f", &scene, &l[0], &l[1], &l[2], &a[0], &a[1], &b[0], &b[1], &foot,
                            &top) != 10)
                continue;
            for (int town = 0; town < 3; ++town)
                for (const int host : {towns[town].Market, towns[town].Entrance, towns[town].Temple}) {
                    if (!wanted(town, host)) continue;
                    const float hostOff = host == towns[town].Temple ? 1.0F : 0.0F;
                    TownLink link;
                    link.Host = host, link.Neighbour = role(scene, town);
                    link.Keep = {{-1.0e6F, 1.0e6F, -1.0e6F, 1.0e6F}};
                    link.Fill = true;
                    link.FillFrom[0] = a[0] - hostOff * templeOffset[0], link.FillFrom[1] = a[1] - hostOff * templeOffset[2];
                    link.FillTo[0] = b[0] - hostOff * templeOffset[0], link.FillTo[1] = b[1] - hostOff * templeOffset[2];
                    link.FillY[0] = foot, link.FillY[1] = link.FillTopTo = top;
                    std::copy(l, l + 3, link.FillLike);
                    // The Temple's front by night darkens its walls in their colours - the Entrance's stone, lit by
                    // its light, would shine white there: tinted as the Temple's own night walls
                    if (town == 1 && host == towns[town].Temple && role(scene, town) == towns[town].Entrance)
                        link.Tint[0] = 0.30F, link.Tint[1] = 0.42F, link.Tint[2] = 0.80F;
                    out.push_back(link);
                }
            ++walls;
        }
    }
    std::fprintf(stderr, "TRIAEVUM_VR town draft: %zu houses, %zu walls from %s\n", houses, walls, path);
}

const std::vector<TownLink> &TownLinks() {
    static const std::vector<TownLink> links = [] {
        std::vector<TownLink> out;
        // Tests: TRIAEVUM_VR_TOWN_LINK="host:neighbour:turn:mx:my:mz:x0:x1:z0:z1[:hx0:hx1:hz0:hz1]" (several
        // with ';') instead of the built-in ones
        if (const char *text = std::getenv("TRIAEVUM_VR_TOWN_LINK")) {
            std::string all = text;
            size_t start = 0U;
            while (start < all.size()) {
                const size_t end = std::min(all.find(';', start), all.size());
                const std::string one = all.substr(start, end - start);
                TownLink link;
                float k[4] = {}, h[4] = {};
                const int read = std::sscanf(one.c_str(), "%d:%d:%d:%f:%f:%f:%f:%f:%f:%f:%f:%f:%f:%f", &link.Host,
                                             &link.Neighbour, &link.Turn, &link.Move[0], &link.Move[1], &link.Move[2], &k[0],
                                             &k[1], &k[2], &k[3], &h[0], &h[1], &h[2], &h[3]);
                if (read >= 10) {
                    link.Keep.push_back({k[0], k[1], k[2], k[3]});
                    if (read >= 14) link.Hide.push_back({h[0], h[1], h[2], h[3]});
                    out.push_back(link);
                }
                start = end + 1U;
            }
            return out;
        }
        // The town by day (the Market Entrance 27, the back alley 30, the Market 32, the Temple of Time's
        // front 35), by night (28, 31, 33, 36) and ruined (29, none, 34, 37). Where they stand:
        // - the Market and the Market Entrance share one frame (their floors meet at z 2257.5; the
        //   Entrance's own begins at z 1813.2): each has the other's past its own ground.
        // - the Temple's front is built 400 west of the Market's own Temple of Time (the same model), but
        //   its approach - walls at z -557 and -320, the first step at x 600 - continues the Market's road
        //   (z -687..-451, ending at x 1120.1) at 520.1 east and 130.5 north: there it stands, steps from
        //   the road's end, and the Market's own Temple is not drawn.
        // - the back alley, a quarter turn round, is the block west of the square seen from behind: its
        //   block (its x -440..441, walls from its z 361) is the square's west row (the Market's z
        //   -440..440, its fronts at x -459.5), its two arms the two streets west of the square (their
        //   outer walls at the Market's z -640 and 660, as the arms' own), its walls beginning where
        //   those streets end (the Market's x -884.5): the alley's (x, z) is the Market's (-z - 524.5, x).
        //   Neither scene has the block's two sides along those streets (425 long, from the street's
        //   end to the row's fronts): the block's own walls round the corner, moved along, stand there.
        //   The alley's north arm narrows at its mouth (its outer wall 35 inside the street's): a wall
        //   made across the step.
        // - the Temple of Time's front is half a model: its west face and its south side, as its camera
        //   sees it - no north face of its north tower, no north wall, the roofs' north slopes not there.
        //   Its south half, turned about its middle (z -1180), stands there, less what the north has.
        struct Town {
            int Entrance, Alley, Market, Temple;
        };
        const auto fill = [&](int host, int like, float ax, float az, float bx, float bz, float foot, float top, float lx, float ly,
                              float lz) {
            TownLink link;
            link.Host = host, link.Neighbour = like;
            link.Keep = {{-1.0e6F, 1.0e6F, -1.0e6F, 1.0e6F}};
            link.Fill = true;
            link.FillFrom[0] = ax, link.FillFrom[1] = az, link.FillTo[0] = bx, link.FillTo[1] = bz;
            link.FillY[0] = foot, link.FillY[1] = link.FillTopTo = top;
            link.FillLike[0] = lx, link.FillLike[1] = ly, link.FillLike[2] = lz;
            out.push_back(link);
        };
        for (const Town &town : {Town{27, 30, 32, 35}, Town{28, 31, 33, 36}, Town{29, -1, 34, 37}}) {
            // The Market's own stand-ins for the courtyard hidden wherever the courtyard is drawn - past its road's
            // end at x 1120.1, the whole courtyard: its Temple of Time 130 units off the real one's, the front of its
            // steps and kerbs (a second, offset flight of steps beside the courtyard's own), and the low blended
            // panel across the road's end at x 1000
            out.push_back({town.Market, town.Temple, 0, {520.1F, 0.0F, -130.5F}, {{1120.1F, 3700.0F, -3000.0F, -440.0F}},
                           {{1120.1F, 3320.0F, -2100.0F, -440.0F}, {990.0F, 1010.0F, -1700.0F, -500.0F}}});
            out.push_back({town.Temple, town.Market, 0, {-520.1F, 0.0F, 130.5F}, {{-1500.0F, 599.8F, -2000.0F, 2500.0F}}, {}});
            out.push_back({town.Entrance, town.Market, 0, {0.0F, 0.0F, 0.0F}, {{-1500.0F, 1500.0F, -2100.0F, 1813.2F}}, {}});
            out.push_back({town.Market, town.Entrance, 0, {0.0F, 0.0F, 0.0F}, {{-1000.0F, 1700.0F, 2257.5F, 3400.0F}}, {}});
            // The land under each: the Market and its Entrance inside the walls, north of the moat; the
            // Temple's front has it under its terrace
            out.push_back({town.Market, town.Market, 0, {0.0F, 0.0F, 0.0F}, {{-3500.0F, 4000.0F, -3500.0F, 2760.0F}}, {}, true});
            out.push_back({town.Entrance, town.Entrance, 0, {0.0F, 0.0F, 0.0F}, {{-3500.0F, 4000.0F, -3500.0F, 2760.0F}}, {}, true});
            out.push_back({town.Temple, town.Temple, 0, {0.0F, 0.0F, 0.0F}, {{-3000.0F, 5000.0F, -4500.0F, 2500.0F}}, {}, true});
            // The Temple's other half: here, and seen from the Market
            for (const int host : {town.Temple, town.Market}) {
                TownLink half{host, town.Temple, 0, {0.0F, 0.0F, 0.0F}, {{1300.0F, 2800.0F, -1580.0F, -1180.0F}}, {}};
                if (host == town.Market) half.Move[0] = 520.1F, half.Move[2] = -130.5F, half.Keep = {{1820.1F, 3320.1F, -1710.5F, -1310.5F}};
                half.Mirror = half.Missing = half.Walls = true;
                half.MirrorZ = -1180.0F;
                half.YMin = 50.0F;
                out.push_back(half);
            }
            if (town.Alley < 0) continue;
            out.push_back({town.Market, town.Alley, 1, {-524.5F, 0.0F, 0.0F}, {{-1900.0F, -884.5F, -1500.0F, 1500.0F}}, {}});
            out.push_back({town.Alley, town.Market, 3, {0.0F, 0.0F, -524.5F}, {{-2100.0F, 2400.0F, -1500.0F, 200.0F}}, {}});
            // The Market's street walls beside the alley's own paving, which has none there
            for (const float side : {-1.0F, 1.0F}) {
                TownLink walls{town.Alley, town.Market, 3, {0.0F, 0.0F, -524.5F},
                               {{side < 0.0F ? -720.0F : 636.0F, side < 0.0F ? -636.0F : 720.0F, 200.0F, 360.0F}}, {}};
                walls.Walls = true;
                out.push_back(walls);
            }
            // The block's two sides along the streets - the square's west row seen from the side, which
            // neither scene has: a wall under its roof, which rises from its eaves over the square (y 320
            // at x -540) to 631 where the alley begins, and under its balcony at the square's corner, so that
            // the side fits the roof - in the Market, its Entrance and the alley, as the row's own upper wall
            for (const float z : {-440.0F, 441.0F}) {
                for (const int host : {town.Market, town.Entrance}) {
                    fill(host, town.Market, -884.5F, z, -561.0F, z, -3.0F, 631.0F, -561.0F, 230.0F, -300.0F);
                    out.back().FillTopTo = 339.0F;
                    fill(host, town.Market, -561.0F, z, -459.5F, z, -3.0F, 160.0F, -561.0F, 230.0F, -300.0F);
                }
                fill(town.Alley, town.Market, z, 360.0F, z, 36.5F, -3.0F, 631.0F, -561.0F, 230.0F, -300.0F);
                out.back().FillTopTo = 339.0F;
                fill(town.Alley, town.Market, z, 36.5F, z, -65.0F, -3.0F, 160.0F, -561.0F, 230.0F, -300.0F);
            }
            // The step at the north arm's mouth
            fill(town.Market, town.Market, -884.5F, -640.0F, -884.5F, -605.0F, -3.0F, 420.0F, -800.0F, 150.0F, -640.0F);
            fill(town.Alley, town.Market, -640.0F, 360.0F, -605.0F, 360.0F, -3.0F, 420.0F, -800.0F, 150.0F, -640.0F);
            out.push_back({town.Alley, town.Alley, 0, {0.0F, 0.0F, 0.0F}, {{-3500.0F, 3500.0F, -3500.0F, 3500.0F}}, {}, true});
        }
        if (const char *draft = std::getenv("TRIAEVUM_VR_TOWN_DRAFT")) {
            std::ifstream file(draft);
            if (file) AddDraftLinks(out, file, draft);
            else std::fprintf(stderr, "TRIAEVUM_VR town draft: cannot read %s\n", draft);
        } else if (TownFilled()) {
            std::istringstream built(kTownFilled);
            AddDraftLinks(out, built, "the built-in town");
        }
        // An area edited in Blender - the Market Entrance (27, 28, 29) and the Market (32, 33, 34) in the Market's
        // frame, the back alley (30, 31) in its own: its own links' pieces and land out - its file has all of them as
        // edited - one link to the file in their place; its links that only hide its stand-ins stay, for the areas
        // that draw it as their neighbour. Hyrule Field's near meshes by the gate (the Wide links below, hosted by the
        // Entrance) are not the town's and are added after this, so they stay.
        for (const int market : {27, 28, 29, 30, 31, 32, 33, 34}) {
            if (!TownOverrideOn() || !std::filesystem::exists(TownOverridePath(market, ".twn"))) continue;
            const auto replaced = [&](const TownLink &link) {
                return link.Host == market && !link.Wide &&
                       (link.Neighbour != market || link.Ground || link.Fill || !link.Keep.empty() || !link.Places.empty());
            };
            // The Market's own draws the edit left as they were stay the game's: what those links hid of them - its
            // stand-ins for the courtyard - still hidden, by links of the edit's own that draw nothing
            std::vector<TownLink> hides;
            for (const auto &link : out)
                if (replaced(link) && !link.Hide.empty()) {
                    TownLink hide;
                    hide.Host = market, hide.Neighbour = kTownOverrideScene + market;
                    hide.Hide = link.Hide, hide.HideYMin = link.HideYMin;
                    hides.push_back(hide);
                }
            std::erase_if(out, replaced);
            out.insert(out.end(), hides.begin(), hides.end());
            // Its list of those untouched draws, by texture: scene_<n>_native.txt, one hex hash a line
            std::ifstream native(TownOverridePath(market, "_native.txt"));
            for (std::string line; std::getline(native, line);)
                if (!line.empty() && line[0] != '#') gTownNative[market].insert(std::strtoull(line.c_str(), nullptr, 16));
            TownLink edited;
            edited.Host = market, edited.Neighbour = kTownOverrideScene + market;
            edited.Keep = {{-1.0e6F, 1.0e6F, -1.0e6F, 1.0e6F}};
            edited.Override = true;
            // The Market Entrance's edit is the Market's model of the town (the Market's own room to z 2257.5, the
            // Entrance's past it): where the two overlap - the Entrance's street from its floor's start (z 1813.2) to
            // there, its two houses (x -585..528) - the Market has only its stand-ins for its own camera (fronts with no
            // roof behind, no west house). There the Entrance's own draws stay as the game draws them (with what the
            // code adds to them: TownOwnBoxes), the edit everywhere round it, cut to that box's edges. x -586 and 550:
            // between the houses' walls and those of the copies beside them (the edit's, x -587 and 574).
            const bool entrance = market >= 27 && market <= 29;
            if (entrance) {
                const std::array<float, 4> street{-586.0F, 550.0F, 1813.2F, 2257.5F};
                gTownOwnBoxes[market] = {street};
                edited.Keep = {{-1.0e6F, 1.0e6F, -1.0e6F, street[2]},
                               {-1.0e6F, 1.0e6F, street[3], 1.0e6F},
                               {-1.0e6F, street[0], street[2], street[3]},
                               {street[1], 1.0e6F, street[2], street[3]}};
            }
            out.push_back(edited);
            std::fprintf(stderr, "TRIAEVUM_VR town: scene %d drawn as edited in Blender (%s; %zu of its own textures' draws untouched, "
                                 "left to the game%s)\n", market, TownOverridePath(market, ".twn").c_str(), gTownNative[market].size(),
                         entrance ? "; its own houses at the street's north end as the game draws them" : "");
        }
        // The castle courtyard (scene 69): its room as the game draws it, and what was added to it in Blender (the
        // mirrored garden wall and its stone backing) drawn beside it as a neighbour's pieces. Nothing is replaced.
        if (TownOverrideOn() && std::filesystem::exists(TownOverridePath(69, "_added.twn"))) {
            TownLink added;
            added.Host = 69, added.Neighbour = kTownAddedScene + 69;
            added.Keep = {{-1.0e6F, 1.0e6F, -1.0e6F, 1.0e6F}};
            out.push_back(added);
            std::fprintf(stderr, "TRIAEVUM_VR town: scene 69 with what was added in Blender (%s)\n",
                         TownOverridePath(69, "_added.twn").c_str());
        }
        // Hyrule Field near the gate (TRIAEVUM_VR_FIELD_SHAPE): the field backdrop's picture is right only near the
        // sight lines it was taken along, and seen from the bridge the moat, the town wall and the ground beside it lie
        // outside its view, so the field's own meshes are drawn there, cut to the ShapeKeep boxes; the shaped picture
        // starts where its land leaves ShapeNearBox.
        // With no picture (kWholeField) the same boxes, out to the field's own edges.
        if (kWholeField || BackdropShapeOn())
            for (const auto &backdrop : TownBackdrops()) {
                if (backdrop.ShapeScene < 0 || backdrop.ShapeKeep.empty()) continue;
                TownLink land;
                land.Host = backdrop.Scene, land.Neighbour = backdrop.ShapeScene;
                land.Move[2] = backdrop.ShapeShiftZ;
                land.Keep = backdrop.ShapeKeep;
                land.Wide = true;
                land.KeepPlainFrom = backdrop.ShapeKeepPlainFrom;
                if (kWholeField) {
                    constexpr float kFieldEdge = 60000.0F;
                    if (land.KeepPlainFrom < land.Keep.size()) land.Keep.resize(land.KeepPlainFrom);
                    land.KeepPlainFrom = SIZE_MAX;
                    for (auto &box : land.Keep) {
                        if (box[0] <= -6000.0F) box[0] = -kFieldEdge;
                        if (box[1] >= 6000.0F) box[1] = kFieldEdge;
                        if (box[3] >= 6500.0F) box[3] = kFieldEdge;
                    }
                }
                if (!kWholeField) std::copy(backdrop.ShapeTint.begin(), backdrop.ShapeTint.end(), land.Tint);   // (else lit as the street, or by its own day)
                out.push_back(land);
            }
        return out;
    }();
    return links;
}

// The land the town stands on: where no area has any ground - past a street's end, behind a row of
// houses - the sky would show below the horizon. One level sheet just under a scene's own floor, as
// wide as the town, in its own ground's texture (its mesh with the most level floor, the texture laid
// as that mesh's largest floor triangle has it): made from the scene's own written meshes, drawn as a
// neighbour's piece is.
const std::vector<TownMesh> *GroundMeshes(int scene, float y, const std::vector<std::array<float, 4>> &boxes) {
    static std::map<int, std::vector<TownMesh>> made;
    const auto found = made.find(scene);
    if (found != made.end()) return found->second.empty() ? nullptr : &found->second;
    auto &out = made[scene];
    const auto *meshes = LoadTownScene(scene);
    if (meshes == nullptr || boxes.empty()) return nullptr;
    const TownMesh *best = nullptr;
    float bestArea = 0.0F;
    std::array<uint32_t, 3> bestTriangle{};
    for (const auto &mesh : *meshes) {
        if (mesh.Light[0] <= 0.01F && mesh.Light[1] <= 0.01F && mesh.Light[2] <= 0.01F) continue;
        if (mesh.Texture->State.WrapS != 2U || mesh.Texture->State.WrapT != 2U) continue;   // A texture that repeats
        if ((mesh.Class & 4U) == 0U) continue;   // Paving, not a translucent sheet: the game's own haze over the land
        float area = 0.0F, largest = 0.0F;
        std::array<uint32_t, 3> triangle{};
        for (size_t i = 0; i + 3U <= mesh.Indices.size(); i += 3U) {
            const auto &a = mesh.Vertices[mesh.Indices[i]], &b = mesh.Vertices[mesh.Indices[i + 1U]], &c = mesh.Vertices[mesh.Indices[i + 2U]];
            if (std::fabs(a.Position[1] - b.Position[1]) > 1.0F || std::fabs(a.Position[1] - c.Position[1]) > 1.0F) continue;
            const float twice = (b.Position[0] - a.Position[0]) * (c.Position[2] - a.Position[2]) -
                                (c.Position[0] - a.Position[0]) * (b.Position[2] - a.Position[2]);
            area += std::fabs(twice) * 0.5F;
            if (std::fabs(twice) > largest) {
                largest = std::fabs(twice);
                triangle = {mesh.Indices[i], mesh.Indices[i + 1U], mesh.Indices[i + 2U]};
            }
        }
        if (area > bestArea) bestArea = area, best = &mesh, bestTriangle = triangle;
    }
    if (best == nullptr || bestArea < 10000.0F) return nullptr;
    // The texture's coordinates over the ground: s = sx x + sz z + s0, as that triangle has them
    const auto &p0 = best->Vertices[bestTriangle[0]], &p1 = best->Vertices[bestTriangle[1]], &p2 = best->Vertices[bestTriangle[2]];
    const float ux = p1.Position[0] - p0.Position[0], uz = p1.Position[2] - p0.Position[2];
    const float vx = p2.Position[0] - p0.Position[0], vz = p2.Position[2] - p0.Position[2];
    const float determinant = ux * vz - uz * vx;
    if (std::fabs(determinant) < 1.0e-3F) return nullptr;
    float gradient[2][2];   // [s or t][x or z]
    for (int c = 0; c < 2; ++c) {
        const float du = p1.St[c] - p0.St[c], dv = p2.St[c] - p0.St[c];
        gradient[c][0] = (du * vz - dv * uz) / determinant;
        gradient[c][1] = (dv * ux - du * vx) / determinant;
    }
    float colour[3] = {};
    for (const auto &vertex : best->Vertices)
        for (int c = 0; c < 3; ++c) colour[c] += static_cast<float>(vertex.Colour[c]);
    for (float &channel : colour) channel /= static_cast<float>(best->Vertices.size());
    std::array<float, 4> span = boxes.front();
    for (const auto &box : boxes)
        span = {std::min(span[0], box[0]), std::max(span[1], box[1]), std::min(span[2], box[2]), std::max(span[3], box[3])};
    constexpr float kCell = 200.0F;
    const auto columns = static_cast<uint32_t>(std::ceil((span[1] - span[0]) / kCell)), rows = static_cast<uint32_t>(std::ceil((span[3] - span[2]) / kCell));
    if (columns == 0U || rows == 0U || columns > 200U || rows > 200U) return nullptr;
    TownMesh ground;
    ground.Texture = best->Texture;
    ground.FragmentKey = best->FragmentKey;
    ground.Cull = best->Cull;
    ground.Class = best->Class;
    for (int c = 0; c < 3; ++c) ground.Light[c] = best->Light[c];
    for (uint32_t row = 0; row <= rows; ++row)
        for (uint32_t column = 0; column <= columns; ++column) {
            MeshVertex vertex{};
            vertex.Position[0] = span[0] + kCell * static_cast<float>(column);
            vertex.Position[1] = y;
            vertex.Position[2] = span[2] + kCell * static_cast<float>(row);
            vertex.Normal[1] = 127;
            for (int c = 0; c < 3; ++c) vertex.Colour[c] = static_cast<uint8_t>(std::clamp(colour[c], 0.0F, 255.0F));
            vertex.Colour[3] = 255U;
            for (int c = 0; c < 2; ++c)
                vertex.St[c] = p0.St[c] + gradient[c][0] * (vertex.Position[0] - p0.Position[0]) +
                               gradient[c][1] * (vertex.Position[2] - p0.Position[2]);
            ground.Vertices.push_back(vertex);
        }
    // Wound as the scene's own floor: that triangle's way round, seen from above
    const bool turned = determinant > 0.0F;
    for (uint32_t row = 0; row < rows; ++row)
        for (uint32_t column = 0; column < columns; ++column) {
            const uint32_t a = row * (columns + 1U) + column, b = a + 1U, c = a + columns + 1U, d = c + 1U;
            // Not under the square's fountain, whose basin lies lower: the land would show through its water
            if (std::fabs(span[0] + kCell * (static_cast<float>(column) + 0.5F)) < 200.0F &&
                std::fabs(span[2] + kCell * (static_cast<float>(row) + 0.5F)) < 200.0F && false)   // Off: the basin has no floor of its own in the middle - the land is its stone there
                continue;
            // A-b along x, a-c along z: a, b, c has x then z, its twice-area positive
            for (const uint32_t index : turned ? std::array<uint32_t, 6>{a, b, c, b, d, c} : std::array<uint32_t, 6>{a, c, b, b, c, d})
                ground.Indices.push_back(index);
        }
    out.push_back(std::move(ground));
    std::fprintf(stderr, "TRIAEVUM_VR town: scene %d's land: %u x %u squares of its ground's texture 0x%016llX at y %.0f\n", scene, columns,
                 rows, static_cast<unsigned long long>(best->Texture->Hash), y);
    return &out;
}

// One upright wall made where two areas' walls leave a step between them (TownLink::Fill): from
// FillFrom to FillTo, from its foot to its top, seen from either side - looking as the wall of the
// scene nearest FillLike (that triangle's texture laid on, its colours, its mesh's light and program).
const std::vector<TownMesh> *FillMeshes(const TownLink &link) {
    static std::map<const TownLink *, std::vector<TownMesh>> made;
    const auto found = made.find(&link);
    if (found != made.end()) return found->second.empty() ? nullptr : &found->second;
    auto &out = made[&link];
    const auto *meshes = LoadTownScene(link.Neighbour);
    if (meshes == nullptr) return nullptr;
    const TownMesh *best = nullptr;
    std::array<uint32_t, 3> bestTriangle{};
    float bestDistance = 1.0e18F;
    const auto repeats = [](uint8_t wrap) { return wrap == 2U || wrap == 3U; };
    for (const auto &mesh : *meshes) {
        if (mesh.Light[0] <= 0.01F && mesh.Light[1] <= 0.01F && mesh.Light[2] <= 0.01F) continue;
        if ((mesh.Class & 4U) == 0U || (mesh.Class & 2U) != 0U) continue;   // A plain wall: depth written, no alpha test
        if (!repeats(mesh.Texture->State.WrapS) || !repeats(mesh.Texture->State.WrapT)) continue;
        for (size_t i = 0; i + 3U <= mesh.Indices.size(); i += 3U) {
            const auto &a = mesh.Vertices[mesh.Indices[i]], &b = mesh.Vertices[mesh.Indices[i + 1U]], &c = mesh.Vertices[mesh.Indices[i + 2U]];
            float u[3], v[3], distance = 0.0F;
            for (int k = 0; k < 3; ++k) {
                u[k] = b.Position[k] - a.Position[k], v[k] = c.Position[k] - a.Position[k];
                const float off = (a.Position[k] + b.Position[k] + c.Position[k]) / 3.0F - link.FillLike[k];
                distance += off * off;
            }
            const float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
            const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (length < 200.0F || std::fabs(n[1]) > 0.2F * length) continue;   // Upright, and no sliver
            if (distance < bestDistance) bestDistance = distance, best = &mesh, bestTriangle = {mesh.Indices[i], mesh.Indices[i + 1U], mesh.Indices[i + 2U]};
        }
    }
    if (best == nullptr) return nullptr;
    const auto &p0 = best->Vertices[bestTriangle[0]], &p1 = best->Vertices[bestTriangle[1]], &p2 = best->Vertices[bestTriangle[2]];
    // Its texture over a wall: per unit along the wall's level direction, and per unit up
    const float nx = (p1.Position[1] - p0.Position[1]) * (p2.Position[2] - p0.Position[2]) -
                     (p1.Position[2] - p0.Position[2]) * (p2.Position[1] - p0.Position[1]);
    const float nz = (p1.Position[0] - p0.Position[0]) * (p2.Position[1] - p0.Position[1]) -
                     (p1.Position[1] - p0.Position[1]) * (p2.Position[0] - p0.Position[0]);
    const float level = std::hypot(nx, nz);
    if (level < 1.0e-3F) return nullptr;
    const float along[2] = {nz / level, -nx / level};
    const float a1 = (p1.Position[0] - p0.Position[0]) * along[0] + (p1.Position[2] - p0.Position[2]) * along[1], y1 = p1.Position[1] - p0.Position[1];
    const float a2 = (p2.Position[0] - p0.Position[0]) * along[0] + (p2.Position[2] - p0.Position[2]) * along[1], y2 = p2.Position[1] - p0.Position[1];
    const float determinant = a1 * y2 - a2 * y1;
    if (std::fabs(determinant) < 1.0e-3F) return nullptr;
    float gradient[2][2];   // [s or t][along or up]
    for (int c = 0; c < 2; ++c) {
        const float du = p1.St[c] - p0.St[c], dv = p2.St[c] - p0.St[c];
        gradient[c][0] = (du * y2 - dv * y1) / determinant;
        gradient[c][1] = (dv * a1 - du * a2) / determinant;
    }
    const float dx = link.FillTo[0] - link.FillFrom[0], dz = link.FillTo[1] - link.FillFrom[1];
    const float width = std::hypot(dx, dz), height = std::max(link.FillY[1], link.FillTopTo) - link.FillY[0];
    if (width < 0.5F || height < 0.5F) return nullptr;
    const auto columns = static_cast<uint32_t>(std::max(1.0F, std::ceil(width / 100.0F))), rows = static_cast<uint32_t>(std::max(1.0F, std::ceil(height / 100.0F)));
    TownMesh wall;
    wall.Texture = best->Texture;
    wall.FragmentKey = best->FragmentKey;
    wall.Cull = best->Cull;
    wall.Class = best->Class;
    for (int c = 0; c < 3; ++c) wall.Light[c] = best->Light[c];
    for (uint32_t row = 0; row <= rows; ++row)
        for (uint32_t column = 0; column <= columns; ++column) {
            MeshVertex vertex{};
            const float a = width * static_cast<float>(column) / static_cast<float>(columns);
            vertex.Position[0] = link.FillFrom[0] + dx / width * a;
            const float top = link.FillY[1] + (link.FillTopTo - link.FillY[1]) * a / width;
            vertex.Position[1] = link.FillY[0] + (top - link.FillY[0]) * static_cast<float>(row) / static_cast<float>(rows);
            vertex.Position[2] = link.FillFrom[1] + dz / width * a;
            vertex.Normal[0] = static_cast<int8_t>(std::lround(dz / width * 127.0F));
            vertex.Normal[2] = static_cast<int8_t>(std::lround(-dx / width * 127.0F));
            for (int c = 0; c < 4; ++c)
                vertex.Colour[c] = static_cast<uint8_t>((static_cast<unsigned>(p0.Colour[c]) + p1.Colour[c] + p2.Colour[c]) / 3U);
            for (int c = 0; c < 2; ++c) vertex.St[c] = p0.St[c] + gradient[c][0] * a + gradient[c][1] * (vertex.Position[1] - p0.Position[1]);
            wall.Vertices.push_back(vertex);
        }
    for (uint32_t row = 0; row < rows; ++row)
        for (uint32_t column = 0; column < columns; ++column) {
            const uint32_t a = row * (columns + 1U) + column, b = a + 1U, c = a + columns + 1U, d = c + 1U;
            for (const uint32_t index : {a, c, b, b, c, d, a, b, c, b, d, c}) wall.Indices.push_back(index);   // Both ways round
        }
    out.push_back(std::move(wall));
    std::fprintf(stderr, "TRIAEVUM_VR town: scene %d's wall made from (%.0f, %.0f) to (%.0f, %.0f), y %.0f to %.0f, in texture 0x%016llX "
                         "(a wall %.0f away from the one asked)\n", link.Host, link.FillFrom[0], link.FillFrom[1], link.FillTo[0], link.FillTo[1],
                 link.FillY[0], link.FillY[1], static_cast<unsigned long long>(best->Texture->Hash), std::sqrt(bestDistance));
    return &out;
}

// The meshes a scene's file holds that are no part of the place: an actor's model the game drew as
// a room draw (a shadow's blob at the origin, a door), its vertices in its own space - the same mesh,
// vertex for vertex, in two of the areas joined here. Their names (texture, vertex count, the first
// and last vertices), for a host and its neighbours.
const std::set<uint64_t> &ModelMeshes(int host);
bool TownDropped(int scene, uint64_t texture, float x, float z);
bool TownDropsTexture(int scene, uint64_t texture);
uint64_t MeshName(const TownMesh &mesh) {
    uint64_t name = (mesh.Texture->Hash ^ 0xCBF29CE484222325ULL) * 0x100000001B3ULL;
    name = (name ^ mesh.Vertices.size()) * 0x100000001B3ULL;
    if (!mesh.Vertices.empty())
        for (const MeshVertex *vertex : {&mesh.Vertices.front(), &mesh.Vertices.back()})
            for (const float value : vertex->Position) {
                uint32_t bits = 0U;
                std::memcpy(&bits, &value, 4U);
                name = (name ^ bits) * 0x100000001B3ULL;
            }
    return name;
}

// Keep the courtyard view and cover the approach, steps and landing with overlapping padded boxes.
// Each view reuses the original vertex buffers and has a persistent index buffer for both eyes and motion.
struct CourtZone {
    float X0, X1, Z0, Z1, Y0, Y1;
};
constexpr std::array<CourtZone, 6> kCourtZones{{
    {1150, 3420, -2960, -760, 40, 175},
    {350, 830, -770, -370, 12, 110},
    {770, 1140, -770, -415, 12, 110},
    {1080, 1530, -870, -415, 12, 145},
    // Continue the street views into the square. Overlap by at least twice
    // the camera margin so the join doesn't revert to the full index list.
    {180, 660, -710, -100, 5, 120},
    {-620, 580, -500, 590, 5, 120},
}};
struct CourtView {
    std::shared_ptr<const std::vector<uint8_t>> Indices;
    uint32_t IndexCount = 0U;
    float Low[3]{}, High[3]{};
};

// A link's triangles in the host's frame, in pieces a 16 bit index reaches, by neighbour mesh
struct LinkPiece {
    const TownMesh *Mesh = nullptr;
    std::vector<MeshVertex> Vertices;
    std::shared_ptr<const std::vector<uint8_t>> Positions, Normals, Indices;
    float Extent = 0.0F;   // its largest texture coordinate (either way)
    uint32_t IndexCount = 0U;
    float Tint[3] = {1.0F, 1.0F, 1.0F};   // (its link's)
    bool Underground = true;              // (all of it below y 0: open water, not the land's overlays)
    bool NoFog = false;                   // (its link's Wide: drawn without the host's fog)
    float Low[3] = {0.0F, 0.0F, 0.0F}, High[3] = {0.0F, 0.0F, 0.0F};   // the box its vertices lie in (host's frame)
    std::shared_ptr<const Fast::Vr::MarketClusters> Clusters;
    // Only the joined Market edit has zone views. Null indices use the original full mesh.
    std::vector<CourtView> Views;
    // Its link's pieces and its place among them: its group in that link's "visible from zone" table (ZoneTable)
    const void *Owner = nullptr;
    uint16_t Group = 0U;
    // On the PC, what it is drawn as while the 3D models are on, if any of it is modelled
    std::shared_ptr<struct PieceModels> Models;
    bool Solid = false;   // (part of those: a model, not flat triangles left as they are)
};
struct PieceModels {
    std::atomic<bool> Done{false};
    std::atomic<const std::vector<LinkPiece> *> Parts{nullptr};   // (none: nothing is drawn)
    // Made again for another texture pack where that may give it another outline; those before are kept, as what is
    // drawn is known by where it is
    const Oot3dVrSolid::Known *Known = nullptr;
    uint64_t PackFor = 0U;
    std::deque<std::vector<LinkPiece>> Made;
};

// ---- 3D models ------------------------------------------------------------------------------------
// The game's flat fences, ladders, railings, bars, wire and vines as solid models made from them (oot3d_vr_solid_*.h):
// vr.cfg models_3d. A draw of theirs keeps the triangles no model stands in for; the models are draws after it.
// TRIAEVUM_VR_TEST_MODELS=n: on and off in turn, n seconds each (comparisons)
bool Models3dOn() {
    static const int turn = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TEST_MODELS");
        return value != nullptr ? std::atoi(value) : 0;
    }();
    if (turn > 0) {
        static const auto start = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count() / turn % 2 != 0;
    }
    return Fast::Vr::CurrentSettings().Models3d;
}

// The first texture, decoded
Oot3dVrSolid::Picture DecodedPicture(const Oot3dNativeGame::Oot3dPicaTextureState &state, std::span<const uint8_t> bytes) {
    Oot3dVrSolid::Picture picture;
    if (state.Type != 0U || !Fast::Extension::DecodePicaTextureRgba8(state.Format, state.Width, state.Height, bytes, picture.Rgba)) return {};
    picture.Width = state.Width, picture.Height = state.Height;
    return picture;
}

// The picture the player's texture pack has in place of one of the game's, made small; else none.
// Waits for the pack: for the models' own thread.
Oot3dVrSolid::Picture PackOutlineOf(const Oot3dNativeGame::Oot3dPicaTextureState &state, std::span<const uint8_t> bytes, uint64_t contentHash,
                                    const Oot3dVrSolid::Picture &picture) {
    static constexpr std::array<uint8_t, 14> bits{32, 24, 16, 16, 16, 16, 16, 8, 8, 8, 4, 4, 4, 8};
    if (!picture.Valid() || state.Format >= bits.size()) return {};
    const size_t size = static_cast<size_t>(state.Width) * state.Height * bits[state.Format] / 8U;
    if (size == 0U || size > bytes.size()) return {};
    for (int tries = 0; tries < 300 && !Oot3dVrSolid::BuildingStopped(); ++tries) {
        const auto found = ::Oot3d::Renderer::AzaharTexturePackRuntime::Instance().ResolveOrQueue(
            {.Width = state.Width, .Height = state.Height, .NativeFormat = state.Format, .MipLevel = 0U, .NativeBytes = bytes.first(size),
             .NativeRgba8 = picture.Rgba, .ContentHash = contentHash});
        if (found.State == ::Oot3d::Renderer::AzaharTextureResolveState::Ready && found.Replacement != nullptr && found.Replacement->Rgba8 != nullptr)
            return Oot3dVrSolid::PackOutline(picture, *found.Replacement->Rgba8, found.Replacement->Width, found.Replacement->Height);
        if (found.State != ::Oot3d::Renderer::AzaharTextureResolveState::Pending) return {};
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return {};
}
std::vector<Oot3dVrSolid::Result> MadeOf(const Oot3dVrSolid::Known &known, const std::vector<Oot3dVrSolid::Triangle> &flat, const Oot3dVrSolid::Picture &picture,
                                         const Oot3dVrSolid::Picture &outline) {
    std::vector<Oot3dVrSolid::Result> made;
    for (const auto *recipe : known.Recipes) {
        const auto own = Oot3dVrSolid::RecipeFor(*recipe, picture, outline);
        made.push_back(Oot3dVrSolid::Build(flat, own.How ? *own.How : *recipe, own.How ? &outline : &picture));
        if (own.How)
            std::fprintf(stderr, "TRIAEVUM_VR 3D models: texture 0x%016llX is %s\n", static_cast<unsigned long long>(recipe->Texture),
                         own.Cut ? "cut from the texture pack's own outline" : "made with its timbers where the texture pack paints them");
    }
    return made;
}
// The texture packs as they are set now
uint64_t PackNow() { return ::Oot3d::Renderer::AzaharTexturePackRuntime::Instance().Generation() + 1U; }

void MakePieceModels(const LinkPiece &piece, const Oot3dVrSolid::Known &known, PieceModels &models);
bool PieceAsModels(const LinkPiece &piece) {
    if (piece.Models == nullptr) return false;
    PieceModels &models = *piece.Models;
    if (models.Known != nullptr && Models3dOn())
        if (const uint64_t pack = PackNow(); models.PackFor != pack) {
            models.PackFor = pack;
            Oot3dVrSolid::BuildLater([&piece, kept = piece.Models] { MakePieceModels(piece, *kept->Known, *kept); });
        }
    return models.Done.load(std::memory_order_acquire) && Models3dOn();
}

// A model is closed and wound as the game's faces that show from one side: where the flat one showed from both, the
// inside of its model need not be drawn
Oot3dNativeGame::Oot3dPicaCullMode SolidCull(Oot3dNativeGame::Oot3dPicaCullMode cull) {
    using Cull = Oot3dNativeGame::Oot3dPicaCullMode;
    return cull != Cull::KeepAll ? cull : VrWorldMirrored() ? Cull::KeepClockwise : Cull::KeepCounterClockwise;
}

// How far from the gate the fences of Hyrule Field are models in the view from the drawbridge: a standalone headset
// leaves those further off flat, a few pixels high from there
#if defined(__ANDROID__)
constexpr float kFieldModelsReach = 2500.0F;
#else
constexpr float kFieldModelsReach = 1.0e9F;
#endif

// A neighbour's flat fences as models: solid from any distance, without what is only shown from nearby
void MakePieceModels(const LinkPiece &piece, const Oot3dVrSolid::Known &known, PieceModels &models) {
    const auto started = std::chrono::steady_clock::now();
    const auto picture = DecodedPicture(piece.Mesh->Texture->State, *piece.Mesh->Texture->Bytes);
    std::vector<uint16_t> indices(piece.Indices->size() / 2U);
    std::memcpy(indices.data(), piece.Indices->data(), indices.size() * 2U);
    std::vector<Oot3dVrSolid::Triangle> flat(indices.size() / 3U);
    std::vector<uint32_t> numbers(flat.size());
    for (size_t f = 0; f < flat.size(); ++f) {
        numbers[f] = static_cast<uint32_t>(f);
        for (size_t c = 0; c < 3U; ++c) {
            const MeshVertex &v = piece.Vertices[indices[f * 3U + c]];
            std::copy(v.Position, v.Position + 3, flat[f][c].Position);
            std::copy(v.Normal, v.Normal + 3, flat[f][c].Normal);
            std::copy(v.Colour, v.Colour + 4, flat[f][c].Colour);
            std::copy(v.St, v.St + 2, flat[f][c].St);
        }
    }
    const size_t all = flat.size();
    if (kWholeField && piece.NoFog) {   // (the field's: those within reach of the gate alone)
        size_t kept = 0U;
        for (size_t f = 0; f < all; ++f) {
            const bool close = std::any_of(flat[f].begin(), flat[f].end(), [](const auto &corner) {
                return std::hypot(corner.Position[0], corner.Position[2] - 3000.0F) < kFieldModelsReach;
            });
            if (close) flat[kept] = flat[f], numbers[kept] = numbers[f], ++kept;
        }
        flat.resize(kept), numbers.resize(kept);
        if (flat.empty()) return;   // (flat as it is)
    }
    Oot3dVrSolid::Picture outline;
    if (!known.Recipes.empty()) outline = PackOutlineOf(piece.Mesh->Texture->State, *piece.Mesh->Texture->Bytes, piece.Mesh->Texture->BaseHash, picture);
    const auto model = Oot3dVrSolid::PackModel(MadeOf(known, flat, picture, outline), flat, numbers, 2400.0);
    std::vector<LinkPiece> parts;
    const auto part = [&] {
        LinkPiece own;
        own.Mesh = piece.Mesh, own.Underground = piece.Underground, own.NoFog = piece.NoFog;
        std::copy(piece.Tint, piece.Tint + 3, own.Tint);
        return own;
    };
    for (const auto &batch : model.Batches) {
        if (batch.Shown != Oot3dVrSolid::Batch::Kind::Always) continue;
        LinkPiece own = part();
        own.Solid = true;
        own.Positions = batch.Positions, own.Normals = batch.Normals, own.Indices = batch.Indices;
        own.IndexCount = batch.IndexCount;
        own.Vertices.resize(batch.St.size());
        for (size_t v = 0; v < own.Vertices.size(); ++v) {
            std::memcpy(own.Vertices[v].Position, batch.Positions->data() + v * 12U, 12U);
            std::memcpy(own.Vertices[v].Normal, batch.Normals->data() + v * 3U, 3U);
            std::memcpy(own.Vertices[v].Colour, batch.Colours->data() + v * 4U, 4U);
            std::copy(batch.St[v].begin(), batch.St[v].end(), own.Vertices[v].St);
            own.Extent = std::max({own.Extent, std::fabs(batch.St[v][0]), std::fabs(batch.St[v][1])});
        }
        std::copy(batch.Bounds.Low, batch.Bounds.Low + 3, own.Low), std::copy(batch.Bounds.High, batch.Bounds.High + 3, own.High);
        parts.push_back(std::move(own));
    }
    const size_t solid = parts.size();
    if (solid == 0U) return;   // (flat as it is)
    if (model.Replaced.size() < all) {   // the rest of the picture, flat
        std::vector<bool> gone(all, false);
        for (const uint32_t f : model.Replaced) gone[f] = true;
        auto left = std::make_shared<std::vector<uint8_t>>();
        for (size_t f = 0; f < all; ++f)
            if (!gone[f]) left->insert(left->end(), piece.Indices->begin() + static_cast<std::ptrdiff_t>(f * 6U), piece.Indices->begin() + static_cast<std::ptrdiff_t>(f * 6U + 6U));
        LinkPiece own = part();
        own.Vertices = piece.Vertices;
        own.Positions = piece.Positions, own.Normals = piece.Normals;
        own.IndexCount = static_cast<uint32_t>(left->size() / 2U), own.Indices = std::move(left);
        own.Extent = piece.Extent;
        std::copy(piece.Low, piece.Low + 3, own.Low), std::copy(piece.High, piece.High + 3, own.High);
        parts.push_back(std::move(own));
    }
    std::fprintf(stderr, "TRIAEVUM_VR 3D models: a neighbour's piece, texture 0x%016llX - %zu triangles in %zu draws, made in %.0f ms\n",
                 static_cast<unsigned long long>(piece.Mesh->Texture->BaseHash), model.Triangles, solid,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    models.Made.push_back(std::move(parts));
    models.Parts.store(&models.Made.back(), std::memory_order_release);
    models.Done.store(true, std::memory_order_release);
}

// (piece: one kept for as long as the game runs - it is read from another thread)
void AddPieceModels(LinkPiece &piece) {
    const Oot3dVrSolid::Known *known = piece.Mesh->Texture != nullptr ? Oot3dVrSolid::Find(piece.Mesh->Texture->BaseHash) : nullptr;
    if (known == nullptr || (known->Recipes.empty() && !known->Caps)) return;
    piece.Models = std::make_shared<PieceModels>();
    if (known->Caps) {
        piece.Models->Made.emplace_back();
        piece.Models->Parts.store(&piece.Models->Made.back(), std::memory_order_release);
        piece.Models->Done.store(true, std::memory_order_release);
    } else {
        piece.Models->Known = known;   // (made as it is first drawn)
    }
}

// Its largest texture coordinate as it is drawn
float PieceExtent(const LinkPiece &piece) {
    if (!PieceAsModels(piece)) return piece.Extent;
    float extent = 0.0F;
    for (const LinkPiece &part : *piece.Models->Parts.load(std::memory_order_acquire)) extent = std::max(extent, part.Extent);
    return extent;
}

// ---- What can be seen of the joined Market's edit from where the eye is (oot3d_vr_zone_vis.h) ----------------
// The Market's floors as merged (the Market's own with the courtyard's, or as edited in Blender): what the player
// can stand on, where the table's points are. Kept as the collision is merged, by scene.
std::mutex gTownFloorsLock;
std::map<int, std::vector<float>> gTownFloors;

// TRIAEVUM_VR_TOWN_ZONES=1 enables zone culling. The square uses nearly every texture,
// so only about 4 of 78 pieces can be culled. The initial bake may take about a minute
// on Quest, so zone culling defaults to off.
bool TownZonesOn() {
    static const bool on = [] {
        const char *text = std::getenv("TRIAEVUM_VR_TOWN_ZONES");
        return text != nullptr && std::strcmp(text, "1") == 0;
    }();
    return on;
}

struct ZoneBake {
    std::atomic<bool> Ready{false};
    Oot3dNativeGame::VrZoneVisTable Table;
};

// The table for a link's pieces (its override's, in a Market whose floors are known): nullptr until it is ready.
// Read from data/vr_cache if one made from exactly these pieces and floors is there, else baked on a thread
// of its own (seconds) and kept there.
const Oot3dNativeGame::VrZoneVisTable *ZoneTable(const std::vector<LinkPiece> &pieces, int host) {
    static std::map<const void *, std::shared_ptr<ZoneBake>> bakes;
    if (!TownZonesOn() || pieces.empty()) return nullptr;
    const void *owner = &pieces;
    if (const auto found = bakes.find(owner); found != bakes.end())
        return found->second != nullptr && found->second->Ready.load(std::memory_order_acquire) ? &found->second->Table : nullptr;
    std::vector<float> floors;
    {
        std::lock_guard<std::mutex> lock(gTownFloorsLock);
        if (const auto found = gTownFloors.find(host); found != gTownFloors.end()) floors = found->second;
    }
    if (floors.empty()) return nullptr;   // Not merged yet: asked again on a later pass
    auto &slot = bakes[owner];
    auto input = std::make_shared<Oot3dNativeGame::VrZoneVisInput>();
    input->Groups = static_cast<uint32_t>(pieces.size());
    for (const auto &piece : pieces) {
        if (piece.Indices == nullptr || piece.Mesh == nullptr) continue;
        const auto *index = reinterpret_cast<const uint16_t *>(piece.Indices->data());
        const uint8_t flags = static_cast<uint8_t>(((piece.Mesh->Class & 4U) != 0U && (piece.Mesh->Class & 2U) == 0U ? 1U : 0U) |
                                                   (piece.Mesh->Cull != 0U ? 2U : 0U));
        for (uint32_t i = 0; i + 3U <= piece.IndexCount; i += 3U) {
            for (int k = 0; k < 3; ++k)
                for (int a = 0; a < 3; ++a) input->Corners.push_back(piece.Vertices[index[i + static_cast<uint32_t>(k)]].Position[a]);
            input->Group.push_back(piece.Group);
            input->Flags.push_back(flags);
        }
    }
    float low[2] = {3.0e38F, 3.0e38F}, high[2] = {-3.0e38F, -3.0e38F};
    for (size_t i = 0; i + 3U <= floors.size(); i += 3U)
        low[0] = std::min(low[0], floors[i]), high[0] = std::max(high[0], floors[i]), low[1] = std::min(low[1], floors[i + 2U]),
        high[1] = std::max(high[1], floors[i + 2U]);
    input->Floors = std::move(floors);
    input->Cell = 200.0F, input->Step = 100.0F;
    input->Origin[0] = std::floor(low[0] / input->Cell) * input->Cell - input->Cell;
    input->Origin[1] = std::floor(low[1] / input->Cell) * input->Cell - input->Cell;
    input->Nx = static_cast<int>(std::ceil((high[0] - input->Origin[0]) / input->Cell)) + 1;
    input->Nz = static_cast<int>(std::ceil((high[1] - input->Origin[1]) / input->Cell)) + 1;
    if (input->Group.empty() || input->Nx > 512 || input->Nz > 512) {
        slot = nullptr;
        return nullptr;
    }
    slot = std::make_shared<ZoneBake>();
    std::error_code ignored;
    const std::string directory = Fast::Vr::DataDirectory() + "/vr_cache";   // (vr_town may be shared with other installs)
    std::filesystem::create_directories(directory, ignored);
    const std::string path = directory + "/scene_" + std::to_string(host) + "_zones.vis";
    std::thread([bake = slot, input, path, host] {
        const uint64_t source = Oot3dNativeGame::VrZoneVisHash(*input);
        const auto start = std::chrono::steady_clock::now();
        bool ok = Oot3dNativeGame::VrZoneVisLoad(path, source, bake->Table);
        size_t samples = 0U;
        const bool loaded = ok;
        if (!ok && Oot3dNativeGame::VrZoneVisBake(*input, bake->Table, &samples)) ok = true, Oot3dNativeGame::VrZoneVisSave(path, bake->Table);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        size_t known = 0U, seen = 0U;
        for (size_t c = 0; ok && c < bake->Table.Known.size(); ++c)
            if (bake->Table.Known[c] != 0U) {
                ++known;
                for (uint32_t g = 0; g < bake->Table.Groups; ++g) seen += bake->Table.GroupSeen(static_cast<int>(c), g) ? 1U : 0U;
            }
        std::fprintf(stderr, "TRIAEVUM_VR town zones: scene %d's edit - %s in %.1f s (%zu triangles in %u pieces, %d x %d cells of %.0f, %zu with "
                             "points, %zu eye points%s): a cell sees %.1f of the pieces on average\n",
                     host, !ok ? "NOT MADE" : loaded ? "what can be seen from where read from the cache" : "what can be seen from where baked",
                     seconds, input->Group.size(), input->Groups, input->Nx, input->Nz, input->Cell, known, samples,
                     loaded ? ", made before" : "", known != 0U ? static_cast<double>(seen) / static_cast<double>(known) : 0.0);
        if (ok) bake->Ready.store(true, std::memory_order_release);
    }).detach();
    return nullptr;
}

// ---- The Temple courtyard's walls as occluders (oot3d_vr_court_wall.h) ---------------------------------------
// The eye positions a piece's triangles are sorted for: the courtyard's floor north of the steps (Link at x 1140 at
// the nearest, his eye at y about 133 as a child), a box - a triangle behind one wall seen from each of its eight
// corners is behind it from anywhere in it (a wall's shadow from a point is convex). The eye counts as there only well
// inside (kCourtZoneMargin): the game's camera the town code decides by moves on with the head until the pictures it is
// drawn for. (What is behind them seen from the eyes themselves the eyes leave out picture by picture as well.)
constexpr float kCourtZoneMargin = 30.0F;

size_t CourtZoneAt(const float eye[3]) {
    for (size_t i = 0; i < kCourtZones.size(); ++i) {
        const auto &z = kCourtZones[i];
        const float bottom = i == 0 ? z.Y0 : z.Y0 + kCourtZoneMargin * 0.5F;
        if (eye[0] >= z.X0 + kCourtZoneMargin && eye[0] <= z.X1 - kCourtZoneMargin &&
            eye[2] >= z.Z0 + kCourtZoneMargin && eye[2] <= z.Z1 - kCourtZoneMargin &&
            eye[1] >= bottom && eye[1] <= z.Y1 - kCourtZoneMargin * 0.5F)
            return i;
    }
    return kCourtZones.size();
}

// Two distant planes for the static mesh only.
// Keep these behind the actual faces so the walls themselves survive the test.
constexpr auto kTownWalls = [] {
    constexpr auto &court = Oot3dNativeGame::kVrCourtWalls;
    std::array<Oot3dNativeGame::VrCourtWall, court.size() + 2> walls{};
    for (size_t i = 0; i < court.size(); ++i) walls[i] = court[i];
    walls[court.size()] = {true, 1044.0F, -1.0F, 96.0F, 520.0F, 8.0F, 304.0F};
    walls[court.size() + 1] = {true, 1039.0F, -1.0F, 572.0F, 992.0F, 8.0F, 304.0F};
    return walls;
}();
static_assert(kTownWalls.size() <= 8);
constexpr uint8_t kCourtWallMask = (1U << Oot3dNativeGame::kVrCourtWalls.size()) - 1U;

// Which of the courtyard's walls (kTownWalls, bit k for wall k) this Market's edited town (32, 33, 34) still has
// where they are said to be: every 4 units of the rectangle covered by a solid face (depth written, not alpha tested)
// facing the courtyard within 6 of its plane
uint8_t TownWallsChecked(int scene) {
    static std::map<int, uint8_t> checked;
    if (const auto found = checked.find(scene); found != checked.end()) return found->second;
    uint8_t &walls = checked[scene];
    walls = 0U;
    if (scene < 32 || scene > 34 || !Oot3dNativeGame::VrCourtOcclusionOn()) return walls;
    const auto *meshes = LoadTownScene(kTownOverrideScene + scene);
    if (meshes == nullptr) return walls;
    constexpr float kStep = 4.0F;
    for (size_t w = 0; w < kTownWalls.size(); ++w) {
        const auto &wall = kTownWalls[w];
        const int axis = wall.ZAxis ? 2 : 0, along = wall.ZAxis ? 0 : 2;
        const int across = static_cast<int>((wall.Across1 - wall.Across0) / kStep) + 1, up = static_cast<int>((wall.Y1 - wall.Y0) / kStep) + 1;
        std::vector<uint8_t> covered(static_cast<size_t>(across * up), 0U);
        for (const auto &mesh : *meshes) {
            if ((mesh.Class & 4U) == 0U || (mesh.Class & 2U) != 0U) continue;
            for (size_t i = 0; i + 3U <= mesh.Indices.size(); i += 3U) {
                if (mesh.Indices[i] >= mesh.Vertices.size() || mesh.Indices[i + 1U] >= mesh.Vertices.size() ||
                    mesh.Indices[i + 2U] >= mesh.Vertices.size())
                    continue;
                const float *p[3] = {mesh.Vertices[mesh.Indices[i]].Position, mesh.Vertices[mesh.Indices[i + 1U]].Position,
                                     mesh.Vertices[mesh.Indices[i + 2U]].Position};
                bool atWall = true;
                for (const float *q : p) atWall = atWall && std::fabs(q[axis] - wall.Plane) <= 6.0F;
                if (!atWall) continue;
                const float u[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
                const float v[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
                const float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
                const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                // Facing the courtyard (wound counter-clockwise, the front), or drawn on both sides
                const float facing = length > 0.0F ? n[axis] * wall.Facing / length : 0.0F;
                if ((mesh.Cull != 0U ? facing : std::fabs(facing)) < 0.9F) continue;
                float low[2] = {3.0e38F, 3.0e38F}, high[2] = {-3.0e38F, -3.0e38F};
                for (const float *q : p)
                    low[0] = std::min(low[0], q[along]), high[0] = std::max(high[0], q[along]),
                    low[1] = std::min(low[1], q[1]), high[1] = std::max(high[1], q[1]);
                const int a0 = std::max(0, static_cast<int>(std::ceil((low[0] - wall.Across0) / kStep)));
                const int a1 = std::min(across - 1, static_cast<int>(std::floor((high[0] - wall.Across0) / kStep)));
                const int b0 = std::max(0, static_cast<int>(std::ceil((low[1] - wall.Y0) / kStep)));
                const int b1 = std::min(up - 1, static_cast<int>(std::floor((high[1] - wall.Y0) / kStep)));
                for (int a = a0; a <= a1; ++a)
                    for (int b = b0; b <= b1; ++b) {
                        const float x = wall.Across0 + static_cast<float>(a) * kStep, y = wall.Y0 + static_cast<float>(b) * kStep;
                        const auto side = [&](const float *e, const float *f) {
                            return (x - f[along]) * (e[1] - f[1]) - (e[along] - f[along]) * (y - f[1]);
                        };
                        const float d1 = side(p[0], p[1]), d2 = side(p[1], p[2]), d3 = side(p[2], p[0]);
                        const bool negative = d1 < 0.0F || d2 < 0.0F || d3 < 0.0F, positive = d1 > 0.0F || d2 > 0.0F || d3 > 0.0F;
                        if (!(negative && positive)) covered[static_cast<size_t>(a * up + b)] = 1U;
                    }
            }
        }
        const auto holes = std::count(covered.begin(), covered.end(), uint8_t{0});
        if (holes == 0) walls = static_cast<uint8_t>(walls | (1U << w));
        std::fprintf(stderr, "TRIAEVUM_VR town courtyard: scene %d's wall %zu (%s %.0f, %.0f..%.0f, y %.0f..%.0f) %s (%lld of %d points uncovered)\n",
                     scene, w, wall.ZAxis ? "z" : "x", wall.Plane, wall.Across0, wall.Across1, wall.Y0, wall.Y1,
                     holes == 0 ? "whole: it hides what is behind it" : "has holes - not used", static_cast<long long>(holes), across * up);
    }
    return walls;
}

// Whether a point is behind one wall of `walls` from every one of the eyes
bool BehindOneCourtWall(uint8_t walls, const float (*eyes)[3], int count, const float *const *points, int pointCount) {
    for (size_t w = 0; w < kTownWalls.size(); ++w) {
        if (((walls >> w) & 1U) == 0U) continue;
        bool all = true;
        for (int e = 0; e < count && all; ++e)
            for (int k = 0; k < pointCount && all; ++k) all = Oot3dNativeGame::VrBehindCourtWall(eyes[e], points[k], kTownWalls[w]);
        if (all) return true;
    }
    return false;
}

uint8_t CourtWallChecked(int scene) {
    return TownWallsChecked(scene) & kCourtWallMask;
}

// A one-sided triangle whose entire zone is behind its plane will be culled from every eye.
// Test the box corner farthest along the normal, in the original mesh frame (mirror flips winding at draw).
bool FacesAwayFromZone(const CourtZone &z, const float *const *p) {
    const float u[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
    const float v[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
    const float x = u[1] * v[2] - u[2] * v[1], y = u[2] * v[0] - u[0] * v[2], w = u[0] * v[1] - u[1] * v[0];
    const float distance = x * ((x > 0 ? z.X1 : z.X0) - p[0][0]) + y * ((y > 0 ? z.Y1 : z.Y0) - p[0][1]) +
                           w * ((w > 0 ? z.Z1 : z.Z0) - p[0][2]);
    return distance < -8.0F * std::sqrt(x * x + y * y + w * w);
}

void CourtPieces(std::vector<LinkPiece> &pieces, int host, uint8_t walls, size_t zone) {
    const auto &z = kCourtZones[zone];
    if (zone == 0) walls &= kCourtWallMask & ~(1U << 5);   // keep the original courtyard view
    else walls &= static_cast<uint8_t>(~(1U << 3));   // use the inset long frontage instead of its shorter, nearly coplanar face
    float corners[8][3];
    for (int c = 0; c < 8; ++c)
        corners[c][0] = (c & 1) != 0 ? z.X1 : z.X0, corners[c][1] = (c & 2) != 0 ? z.Y1 : z.Y0, corners[c][2] = (c & 4) != 0 ? z.Z1 : z.Z0;
    size_t all = 0U, kept = 0U, emptied = 0U;
    for (auto &piece : pieces) {
        if (piece.Indices == nullptr) continue;
        auto &view = piece.Views.emplace_back();
        const bool oneSided = zone != 0 && piece.Mesh->Cull == static_cast<uint8_t>(Oot3dNativeGame::Oot3dPicaCullMode::KeepCounterClockwise);
        const auto *index = reinterpret_cast<const uint16_t *>(piece.Indices->data());
        std::vector<uint16_t> seen;
        seen.reserve(piece.IndexCount);
        for (int axis = 0; axis < 3; ++axis) view.Low[axis] = 3.0e38F, view.High[axis] = -3.0e38F;
        for (uint32_t i = 0; i + 3U <= piece.IndexCount; i += 3U) {
            // Behind one wall from every corner, all three of its corners (the triangle then is behind it from anywhere
            // in the zone: the shadow of a rectangle is convex, and so is the set of eyes from which a point is hidden)
            const float *points[3] = {piece.Vertices[index[i]].Position, piece.Vertices[index[i + 1U]].Position,
                                      piece.Vertices[index[i + 2U]].Position};
            if ((oneSided && FacesAwayFromZone(z, points)) || BehindOneCourtWall(walls, corners, 8, points, 3)) continue;
            for (int k = 0; k < 3; ++k) {
                const uint16_t v = index[i + static_cast<uint32_t>(k)];
                seen.push_back(v);
                for (int axis = 0; axis < 3; ++axis)
                    view.Low[axis] = std::min(view.Low[axis], piece.Vertices[v].Position[axis]),
                    view.High[axis] = std::max(view.High[axis], piece.Vertices[v].Position[axis]);
            }
        }
        all += piece.IndexCount / 3U, kept += seen.size() / 3U;
        emptied += seen.empty() ? 1U : 0U;
        if (seen.size() == piece.IndexCount) continue;
        auto bytes = std::make_shared<std::vector<uint8_t>>(seen.size() * 2U);
        if (!seen.empty()) std::memcpy(bytes->data(), seen.data(), bytes->size());
        view.Indices = std::move(bytes);
        view.IndexCount = static_cast<uint32_t>(seen.size());
    }
    std::fprintf(stderr, "TRIAEVUM_VR town courtyard: scene %d's edit seen from zone %zu: %zu of its %zu triangles (%zu of %zu pieces "
                         "empty)\n", host, zone, kept, all, emptied, pieces.size());
}

const std::vector<LinkPiece> &LinkPieces(const TownLink &link) {
    static std::map<const TownLink *, std::vector<LinkPiece>> prepared;
    const auto found = prepared.find(&link);
    if (found != prepared.end()) return found->second;
    auto &pieces = prepared[&link];
    const auto *meshes = link.Ground ? GroundMeshes(link.Neighbour, link.GroundY, link.Keep)
                         : link.Fill ? FillMeshes(link) : LoadTownScene(link.Neighbour);
    if (meshes == nullptr) return pieces;
    // A half built model's other half: what the model has already - its own triangles' centres - is left out
    std::unordered_multimap<uint64_t, std::array<float, 3>> own;
    const auto cell = [](float x, float y, float z) {
        const auto part = [](float value) { return static_cast<uint64_t>(static_cast<int64_t>(std::floor(value / 8.0F)) & 0x1FFFFF); };
        return part(x) | (part(y) << 21U) | (part(z) << 42U);
    };
    // ... and what it has in the same plane cut into other triangles: the Temple's west face is whole,
    // north half too - its mirrored copy would lie on it, cut otherwise, and the two would flicker
    // against each other. A mirrored triangle whose middle and corners all lie on the model's own, in
    // their plane, is left out.
    struct OwnTriangle {
        std::array<std::array<float, 3>, 3> P;
        std::array<float, 3> N;
    };
    std::vector<OwnTriangle> ownTriangles;
    std::unordered_multimap<uint64_t, uint32_t> ownGrid;   // 64 unit cells across x and z
    const auto flatCell = [](float x, float z) {
        const auto part = [](float value) { return static_cast<uint64_t>(static_cast<int64_t>(std::floor(value / 64.0F)) & 0x1FFFFF); };
        return part(x) | (part(z) << 21U);
    };
    const auto faceNormal = [](const std::array<std::array<float, 3>, 3> &p, float *area) {
        const float u[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
        const float w[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
        std::array<float, 3> n{u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
        const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        *area = length * 0.5F;
        if (length > 0.0F)
            for (float &value : n) value /= length;
        return n;
    };
    if (link.Missing)
        for (const auto &mesh : *meshes)
            for (size_t i = 0; i + 3U <= mesh.Indices.size(); i += 3U) {
                std::array<float, 3> centre{};
                for (int k = 0; k < 3; ++k)
                    centre[static_cast<size_t>(k)] = (mesh.Vertices[mesh.Indices[i]].Position[k] + mesh.Vertices[mesh.Indices[i + 1U]].Position[k] +
                                                      mesh.Vertices[mesh.Indices[i + 2U]].Position[k]) / 3.0F;
                own.emplace(cell(centre[0], centre[1], centre[2]), centre);
                OwnTriangle triangle{};
                for (int c = 0; c < 3; ++c)
                    for (int k = 0; k < 3; ++k)
                        triangle.P[static_cast<size_t>(c)][static_cast<size_t>(k)] = mesh.Vertices[mesh.Indices[i + static_cast<size_t>(c)]].Position[k];
                float area = 0.0F;
                triangle.N = faceNormal(triangle.P, &area);
                if (area < 1.0F) continue;
                const auto number = static_cast<uint32_t>(ownTriangles.size());
                ownTriangles.push_back(triangle);
                float low[2] = {1.0e9F, 1.0e9F}, high[2] = {-1.0e9F, -1.0e9F};
                for (const auto &corner : triangle.P)
                    low[0] = std::min(low[0], corner[0]), high[0] = std::max(high[0], corner[0]),
                    low[1] = std::min(low[1], corner[2]), high[1] = std::max(high[1], corner[2]);
                for (float x = std::floor(low[0] / 64.0F) * 64.0F; x <= high[0]; x += 64.0F)
                    for (float z = std::floor(low[1] / 64.0F) * 64.0F; z <= high[1]; z += 64.0F)
                        ownGrid.emplace(flatCell(x + 1.0F, z + 1.0F), number);
            }
    const auto onOwn = [&](const std::array<std::array<float, 3>, 3> &p) {
        float area = 0.0F;
        const auto n = faceNormal(p, &area);
        if (area < 1.0F) return false;
        std::array<std::array<float, 3>, 4> points{};
        for (int k = 0; k < 3; ++k) points[0][static_cast<size_t>(k)] = (p[0][k] + p[1][k] + p[2][k]) / 3.0F;
        for (int c = 0; c < 3; ++c)
            for (int k = 0; k < 3; ++k)
                points[static_cast<size_t>(c) + 1U][static_cast<size_t>(k)] = 0.9F * p[static_cast<size_t>(c)][static_cast<size_t>(k)] + 0.1F * points[0][static_cast<size_t>(k)];
        for (const auto &q : points) {
            bool found = false;
            const auto range = ownGrid.equal_range(flatCell(q[0], q[2]));
            for (auto at = range.first; at != range.second && !found; ++at) {
                const OwnTriangle &o = ownTriangles[at->second];
                if (std::fabs(n[0] * o.N[0] + n[1] * o.N[1] + n[2] * o.N[2]) < 0.995F) continue;
                if (std::fabs(o.N[0] * (q[0] - o.P[0][0]) + o.N[1] * (q[1] - o.P[0][1]) + o.N[2] * (q[2] - o.P[0][2])) > 2.0F) continue;
                // Inside it, seen along its plane's main axis
                const int skip = std::fabs(o.N[0]) > std::fabs(o.N[1]) ? (std::fabs(o.N[0]) > std::fabs(o.N[2]) ? 0 : 2)
                                                                       : (std::fabs(o.N[1]) > std::fabs(o.N[2]) ? 1 : 2);
                const int a = skip == 0 ? 1 : 0, b = skip == 2 ? 1 : 2;
                const auto side = [&](const std::array<float, 3> &u, const std::array<float, 3> &v) {
                    return (q[a] - v[a]) * (u[b] - v[b]) - (u[a] - v[a]) * (q[b] - v[b]);
                };
                const float d1 = side(o.P[0], o.P[1]), d2 = side(o.P[1], o.P[2]), d3 = side(o.P[2], o.P[0]);
                const bool negative = d1 < -1.0e-3F || d2 < -1.0e-3F || d3 < -1.0e-3F;
                const bool positive = d1 > 1.0e-3F || d2 > 1.0e-3F || d3 > 1.0e-3F;
                found = !(negative && positive);
            }
            if (!found) return false;
        }
        return true;
    };
    const auto has = [&](const std::array<float, 3> &centre) {
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dz = -1; dz <= 1; ++dz) {
                    const auto range = own.equal_range(cell(centre[0] + 8.0F * static_cast<float>(dx), centre[1] + 8.0F * static_cast<float>(dy),
                                                            centre[2] + 8.0F * static_cast<float>(dz)));
                    for (auto at = range.first; at != range.second; ++at)
                        if (std::fabs(at->second[0] - centre[0]) < 1.5F && std::fabs(at->second[1] - centre[1]) < 1.5F &&
                            std::fabs(at->second[2] - centre[2]) < 1.5F)
                            return true;
                }
        return false;
    };
    size_t had = 0U;
    std::vector<TownPlace> places = link.Places;
    if (places.empty()) {
        TownPlace only;
        only.Turn = link.Turn, only.Keep = link.Keep;
        std::copy(link.Move, link.Move + 3, only.Move);
        places.push_back(only);
    }
    const TownPlace *place = &places.front();
    const auto turn = [&](float x, float z, float out[2]) {
        switch (place->Turn & 3) {
        case 1: out[0] = -z, out[1] = x; break;
        case 2: out[0] = -x, out[1] = -z; break;
        case 3: out[0] = z, out[1] = -x; break;
        default: out[0] = x, out[1] = z; break;
        }
    };
    // The neighbour's meshes of one texture and fragment program as one piece: fewer draws, fewer
    // hosts needed
    std::vector<const TownMesh *> ordered;
    for (const auto &mesh : *meshes) ordered.push_back(&mesh);
    const auto group = [](const TownMesh *m) {
        return std::make_tuple(m->Texture.get(), m->FragmentKey, m->Cull, m->Class, m->Light[0], m->Light[1], m->Light[2]);
    };
    std::stable_sort(ordered.begin(), ordered.end(), [&](const TownMesh *a, const TownMesh *b) { return group(a) < group(b); });
    size_t triangles = 0U;
    LinkPiece piece;
    std::vector<uint16_t> indices;
    std::unordered_map<uint64_t, uint16_t> remap;   // A vertex's number and its texture's shift
    const TownMesh *current = nullptr;
    const auto finish = [&] {
        remap.clear();
        if (indices.empty()) return;
        auto positions = std::make_shared<std::vector<uint8_t>>(piece.Vertices.size() * 12U);
        auto normals = std::make_shared<std::vector<uint8_t>>(piece.Vertices.size() * 3U);
        for (int axis = 0; axis < 3; ++axis) piece.Low[axis] = 3.0e38F, piece.High[axis] = -3.0e38F;
        for (size_t v = 0; v < piece.Vertices.size(); ++v) {
            std::memcpy(positions->data() + v * 12U, piece.Vertices[v].Position, 12U);
            std::memcpy(normals->data() + v * 3U, piece.Vertices[v].Normal, 3U);
            piece.Underground = piece.Underground && piece.Vertices[v].Position[1] < 0.0F;
            piece.Extent = std::max({piece.Extent, std::fabs(piece.Vertices[v].St[0]), std::fabs(piece.Vertices[v].St[1])});
            for (int axis = 0; axis < 3; ++axis)
                piece.Low[axis] = std::min(piece.Low[axis], piece.Vertices[v].Position[axis]),
                piece.High[axis] = std::max(piece.High[axis], piece.Vertices[v].Position[axis]);
        }
        auto index = std::make_shared<std::vector<uint8_t>>(indices.size() * 2U);
        std::memcpy(index->data(), indices.data(), index->size());
        piece.Mesh = current;
        piece.Positions = std::move(positions), piece.Normals = std::move(normals), piece.Indices = std::move(index);
        piece.IndexCount = static_cast<uint32_t>(indices.size());
        if (link.Override && link.Host == 32 && link.Neighbour == kTownOverrideScene + 32 &&
            Fast::Vr::MarketClusterMode() != 0)
            piece.Clusters = Fast::Vr::MarketClusters::Build(piece.Positions, piece.Indices);
        std::copy(link.Tint, link.Tint + 3, piece.Tint);
        piece.NoFog = link.Wide;
        triangles += indices.size() / 3U;
        pieces.push_back(std::move(piece));
        piece = LinkPiece{};
        indices.clear();
    };
    for (const TownMesh *meshPointer : ordered) {
        const TownMesh &mesh = *meshPointer;
        // Not its sky: the cloud layer every scene draws round the middle - unlit, the room light's
        // uniform all zero - nor anything as wide as the far hills; the host has its own
        {
            float low[2] = {1.0e9F, 1.0e9F}, high[2] = {-1.0e9F, -1.0e9F};
            for (const auto &vertex : mesh.Vertices) {
                low[0] = std::min(low[0], vertex.Position[0]), high[0] = std::max(high[0], vertex.Position[0]);
                low[1] = std::min(low[1], vertex.Position[2]), high[1] = std::max(high[1], vertex.Position[2]);
            }
            const bool unlit = mesh.Light[0] <= 0.01F && mesh.Light[1] <= 0.01F && mesh.Light[2] <= 0.01F;
            const bool made = link.Ground || link.Fill || link.Override || link.Wide;   // (the land is as wide as the town; an edit is as made)
            if (!made && (unlit || high[0] - low[0] > 6000.0F || high[1] - low[1] > 6000.0F)) continue;
            // (open land kept wide, but not the haze sheet round its world: 57600 across, at ground height)
            if (link.Wide && (unlit || high[0] - low[0] > 50000.0F || high[1] - low[1] > 50000.0F)) continue;
            if (!made && ModelMeshes(link.Host).contains(MeshName(mesh))) continue;
            if (mesh.Texture != nullptr && TownNotScenery(mesh.Texture->Hash)) continue;
        }
        if (current == nullptr || group(current) != group(meshPointer)) {
            finish();
            current = meshPointer;
        }
        for (const TownPlace &where : places) {
        place = &where;
        remap.clear();   // Its own vertices' numbers
        std::vector<MeshVertex> moved(mesh.Vertices.size());
        for (size_t v = 0; v < moved.size(); ++v) {
            moved[v] = mesh.Vertices[v];
            float p[2], n[2];
            float z = mesh.Vertices[v].Position[2], normalZ = static_cast<float>(mesh.Vertices[v].Normal[2]);
            if (link.Mirror) z = 2.0F * link.MirrorZ - z, normalZ = -normalZ;
            turn(mesh.Vertices[v].Position[0], z, p);
            turn(static_cast<float>(mesh.Vertices[v].Normal[0]), normalZ, n);
            moved[v].Position[0] = p[0] + place->Move[0];
            moved[v].Position[1] = mesh.Vertices[v].Position[1] + place->Move[1];
            moved[v].Position[2] = p[1] + place->Move[2];
            moved[v].Normal[0] = static_cast<int8_t>(std::clamp(n[0], -127.0F, 127.0F));
            moved[v].Normal[2] = static_cast<int8_t>(std::clamp(n[1], -127.0F, 127.0F));
            // The other half 2 in from its faces: where it still meets the model's own, in part, the own
            // is in front - not the two fighting
            if (link.Mirror && link.Missing) {
                const float normal[3] = {static_cast<float>(moved[v].Normal[0]), static_cast<float>(moved[v].Normal[1]),
                                         static_cast<float>(moved[v].Normal[2])};
                const float length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
                if (length > 1.0F)
                    for (int k = 0; k < 3; ++k) moved[v].Position[k] -= 2.0F * normal[k] / length;
            }
        }
        // Each triangle: whole if it lies in a Keep box, cut to the box if it crosses its edge (the seam
        // with the host's own ground is exact: no neighbour's floor lying in the host's)
        const auto between = [](const MeshVertex &a, const MeshVertex &b, float k) {
            MeshVertex out = a;
            for (int c = 0; c < 3; ++c) out.Position[c] = a.Position[c] + (b.Position[c] - a.Position[c]) * k;
            for (int c = 0; c < 4; ++c)
                out.Colour[c] = static_cast<uint8_t>(std::lround(static_cast<float>(a.Colour[c]) +
                                                                 (static_cast<float>(b.Colour[c]) - static_cast<float>(a.Colour[c])) * k));
            for (int c = 0; c < 2; ++c) out.St[c] = a.St[c] + (b.St[c] - a.St[c]) * k;
            return out;
        };
        for (size_t i = 0; i + 3U <= mesh.Indices.size(); i += 3U) {
            uint32_t t[3] = {mesh.Indices[i], mesh.Indices[i + 1U], mesh.Indices[i + 2U]};
            if (t[0] >= moved.size() || t[1] >= moved.size() || t[2] >= moved.size()) continue;
            if (link.Mirror) std::swap(t[1], t[2]);   // Turned about: wound the other way
            if (link.Walls && std::fabs(moved[t[0]].Position[1] - moved[t[1]].Position[1]) < 1.0F &&
                std::fabs(moved[t[0]].Position[1] - moved[t[2]].Position[1]) < 1.0F)
                continue;
            // What the neighbour hides of itself - its stand-ins hidden where it is drawn as itself - hidden
            // here too: else, seen from next door, an old facade and the house that replaces it would overlap
            if (!link.Ground && !link.Fill) {
                bool hidden = false;
                for (const auto &own : TownLinks()) {
                    if (own.Host != link.Neighbour || own.Neighbour != link.Neighbour || own.Hide.empty()) continue;
                    for (const auto &box : own.Hide) {
                        bool all = true;
                        for (int k = 0; k < 3 && all; ++k) {
                            const auto &q = mesh.Vertices[t[k]].Position;
                            all = q[0] >= box[0] && q[0] <= box[1] && q[2] >= box[2] && q[2] <= box[3] && q[1] > own.HideYMin;
                        }
                        hidden = hidden || all;
                    }
                }
                if (hidden) continue;
            }
            if (mesh.Texture != nullptr && TownDropsTexture(link.Neighbour, mesh.Texture->Hash)) {
                const float mx = (mesh.Vertices[t[0]].Position[0] + mesh.Vertices[t[1]].Position[0] + mesh.Vertices[t[2]].Position[0]) / 3.0F;
                const float mz = (mesh.Vertices[t[0]].Position[2] + mesh.Vertices[t[1]].Position[2] + mesh.Vertices[t[2]].Position[2]) / 3.0F;
                if (TownDropped(link.Neighbour, mesh.Texture->Hash, mx, mz)) continue;
            }
            if (link.Missing) {
                std::array<float, 3> centre{};
                for (int k = 0; k < 3; ++k)
                    centre[static_cast<size_t>(k)] = (mesh.Vertices[t[0]].Position[k] + mesh.Vertices[t[1]].Position[k] + mesh.Vertices[t[2]].Position[k]) / 3.0F;
                if (link.Mirror) centre[2] = 2.0F * link.MirrorZ - centre[2];
                std::array<std::array<float, 3>, 3> corners{};
                for (int c = 0; c < 3; ++c)
                    for (int k = 0; k < 3; ++k) corners[static_cast<size_t>(c)][static_cast<size_t>(k)] = mesh.Vertices[t[c]].Position[k];
                if (link.Mirror)
                    for (auto &corner : corners) corner[2] = 2.0F * link.MirrorZ - corner[2];
                if (has(centre) || onOwn(corners)) {
                    ++had;
                    continue;
                }
            }
            // A Keep box's four sides, and the link's floor
            const int sides = link.YMin > -1.0e8F ? 5 : 4;
            for (size_t boxAt = 0; boxAt < place->Keep.size(); ++boxAt) {
                auto box = place->Keep[boxAt];
                // Let the last gable finish above the north edge of the entrance paving.
                // Keep the native house and street surface on the other side.
                if (link.Override && (link.Host == 27 || link.Host == 28 || link.Host == 29) && box[3] == 1813.2F) {
                    const auto facade = [&](uint32_t index) {
                        const auto &p = moved[index].Position;
                        return p[0] >= 74.0F && p[0] <= 545.0F && p[1] >= -2.0F && p[1] <= 564.0F &&
                               p[2] >= 1400.0F && p[2] <= 1873.0F;
                    };
                    const auto underStreet = [&](uint32_t index) {
                        const auto &p = moved[index].Position;
                        return p[0] >= -301.0F && p[0] <= -99.0F && p[1] >= -3.1F && p[1] <= -2.9F &&
                               p[2] >= 1699.0F && p[2] <= 2101.0F;
                    };
                    const bool aboveGround = moved[t[0]].Position[1] > 0.5F || moved[t[1]].Position[1] > 0.5F ||
                                             moved[t[2]].Position[1] > 0.5F;
                    if (aboveGround && facade(t[0]) && facade(t[1]) && facade(t[2])) box[3] = 1873.0F;
                    if (link.Host == 29) {
                        // Only the west gable and missing crate faces extend into the native adult street.
                        const auto west = [&](uint32_t index) {
                            const auto &p = moved[index].Position;
                            return p[0] >= -225.0F && p[0] <= -52.0F && p[1] >= -2.0F && p[1] <= 530.0F &&
                                   p[2] >= 1560.0F && p[2] <= 1842.0F;
                        };
                        const auto crates = [&](uint32_t index) {
                            const auto &p = moved[index].Position;
                            return p[0] >= -172.0F && p[0] <= -65.0F && p[1] >= -3.0F && p[1] <= 92.0F &&
                                   p[2] >= 2161.0F && p[2] <= 2247.0F;
                        };
                        if (aboveGround && west(t[0]) && west(t[1]) && west(t[2])) box[3] = 1842.0F;
                        if (crates(t[0]) && crates(t[1]) && crates(t[2])) box[3] = 2247.0F;
                    } else if (underStreet(t[0]) && underStreet(t[1]) && underStreet(t[2])) {
                        box[3] = 2101.0F;
                    }
                }
                // Both fences end just inside the native street. Preserve
                // their end posts without bringing back the stand-in houses or paving.
                if (link.Override && (link.Host == 27 || link.Host == 28 || link.Host == 29) && box[2] == 2257.5F) {
                    const auto onRail = [&](uint32_t index) {
                        const auto &p = moved[index].Position;
                        return ((p[0] >= -193.6F && p[0] <= -183.4F) || (p[0] >= 177.8F && p[0] <= 188.1F)) &&
                               p[1] >= -8.1F && p[1] <= 51.0F && p[2] >= 2239.5F && p[2] <= 2557.5F;
                    };
                    if (onRail(t[0]) && onRail(t[1]) && onRail(t[2])) box[2] = 2239.5F;
                    // The native entrance draws the house. The edit supplies just the
                    // missing dormer faces, framing and soffit over its south wall.
                    const auto onEaves = [&](uint32_t index) {
                        const auto &p = moved[index].Position;
                        return p[0] >= 76.0F && p[0] <= 538.0F && p[1] >= 268.0F && p[1] <= 460.0F &&
                               p[2] >= 2110.0F && p[2] <= 2259.0F;
                    };
                    const auto onGable = [&](uint32_t index) {
                        const auto &p = moved[index].Position;
                        return p[0] >= 77.0F && p[0] <= 95.0F && p[1] >= 276.0F && p[1] <= 560.0F &&
                               p[2] >= 1856.0F && p[2] <= 2254.0F;
                    };
                    if (onGable(t[0]) && onGable(t[1]) && onGable(t[2])) box[2] = 1856.0F;
                    else if (onEaves(t[0]) && onEaves(t[1]) && onEaves(t[2])) box[2] = 2110.0F;
                }
                if (boxAt >= link.KeepPlainFrom && mesh.Class != 5U) continue;
                const auto axisOf = [](int side) { return side < 2 ? 0 : side < 4 ? 2 : 1; };
                const auto edgeOf = [&](int side) { return side < 4 ? box[static_cast<size_t>(side)] : link.YMin; };
                bool inside = true, outside = false;
                for (int side = 0; side < sides; ++side) {
                    const int axis = axisOf(side);
                    const bool low = (side & 1) == 0;
                    int out = 0;
                    for (uint32_t index : t)
                        out += (low ? moved[index].Position[axis] < edgeOf(side) : moved[index].Position[axis] > edgeOf(side)) ? 1 : 0;
                    inside = inside && out == 0;
                    outside = outside || out == 3;
                }
                if (outside) continue;
                if (piece.Vertices.size() + 12U > 60000U || indices.size() + 30U > 60000U) finish();
                // A repeating texture's coordinates brought near zero, triangle by triangle - whole
                // repeats, pairs of them where it mirrors: a floor tiled fifteen times across is past the
                // reach of a host's 16 bit coordinates as it stands. PICA wraps: 2 repeat, 3 mirrored.
                int shift[2] = {0, 0};
                const uint8_t wrap[2] = {mesh.Texture->State.WrapS, mesh.Texture->State.WrapT};
                for (int c = 0; c < 2; ++c) {
                    if (wrap[c] != 2U && wrap[c] != 3U) continue;
                    const float least = std::min({moved[t[0]].St[c], moved[t[1]].St[c], moved[t[2]].St[c]});
                    shift[c] = wrap[c] == 3U ? 2 * static_cast<int>(std::floor(least * 0.5F)) : static_cast<int>(std::floor(least));
                }
                const auto shifted = [&](uint32_t index) {
                    MeshVertex vertex = moved[index];
                    vertex.St[0] -= static_cast<float>(shift[0]), vertex.St[1] -= static_cast<float>(shift[1]);
                    return vertex;
                };
                if (inside) {
                    for (uint32_t index : t) {
                        const uint64_t name = index | (static_cast<uint64_t>(static_cast<uint16_t>(shift[0])) << 32U) |
                                              (static_cast<uint64_t>(static_cast<uint16_t>(shift[1])) << 48U);
                        auto [at, added] = remap.try_emplace(name, static_cast<uint16_t>(piece.Vertices.size()));
                        if (added) piece.Vertices.push_back(shifted(index));
                        indices.push_back(at->second);
                    }
                    continue;
                }
                std::vector<MeshVertex> polygon{shifted(t[0]), shifted(t[1]), shifted(t[2])}, next;
                for (int side = 0; side < sides && polygon.size() >= 3U; ++side) {
                    const int axis = axisOf(side);
                    const bool low = (side & 1) == 0;
                    const float edge = edgeOf(side);
                    const auto in = [&](const MeshVertex &v) { return low ? v.Position[axis] >= edge : v.Position[axis] <= edge; };
                    next.clear();
                    for (size_t v = 0; v < polygon.size(); ++v) {
                        const MeshVertex &a = polygon[v], &b = polygon[(v + 1U) % polygon.size()];
                        if (in(a)) next.push_back(a);
                        if (in(a) != in(b)) next.push_back(between(a, b, (edge - a.Position[axis]) / (b.Position[axis] - a.Position[axis])));
                    }
                    polygon.swap(next);
                }
                if (polygon.size() < 3U) continue;
                const auto first = static_cast<uint16_t>(piece.Vertices.size());
                for (const auto &vertex : polygon) piece.Vertices.push_back(vertex);
                for (size_t v = 1; v + 1U < polygon.size(); ++v) {
                    indices.push_back(first);
                    indices.push_back(static_cast<uint16_t>(first + v));
                    indices.push_back(static_cast<uint16_t>(first + v + 1U));
                }
            }
        }
        }
    }
    finish();
    for (size_t p = 0; p < pieces.size(); ++p) pieces[p].Owner = &pieces, pieces[p].Group = static_cast<uint16_t>(p);
    for (LinkPiece &one : pieces) AddPieceModels(one);
    if (link.Override)
        if (const uint8_t walls = TownWallsChecked(link.Host); (walls & kCourtWallMask) != 0U)
            for (size_t zone = 0; zone < kCourtZones.size(); ++zone) CourtPieces(pieces, link.Host, walls, zone);
    std::fprintf(stderr, "TRIAEVUM_VR town: scene %d drawn in scene %d: %zu pieces, %zu triangles%s\n", link.Neighbour,
                 link.Host, pieces.size(), triangles,
                 link.Missing ? (" (its other half; " + std::to_string(had) + " it has already left out)").c_str() : link.Fill ? " (a wall made)" : "");
    return pieces;
}

bool TownRebuildOn() {
    // TRIAEVUM_VR_TOWN_WALLS=1 or 0 overrides vr.cfg first_person_town - tests and comparisons
    if (const char *value = std::getenv("TRIAEVUM_VR_TOWN_WALLS")) return value[0] != '0';
    return Fast::Vr::CurrentSettings().TownRebuild;
}

// Tests: TRIAEVUM_VR_TOWN_NO_TEXTURE="hash,hash" (hex) - the town's draws of those textures (the
// scene's own, and its neighbours' pieces) are not drawn: which draw is the thing seen
bool TownTextureOff(uint64_t hash) {
    static const std::set<uint64_t> off = [] {
        std::set<uint64_t> ids;
        if (const char *value = std::getenv("TRIAEVUM_VR_TOWN_NO_TEXTURE")) {
            std::string text = value;
            for (size_t at = 0; at < text.size();) {
                const size_t comma = text.find(',', at);
                const std::string part = text.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
                if (!part.empty()) ids.insert(std::strtoull(part.c_str(), nullptr, 16));
                if (comma == std::string::npos) break;
                at = comma + 1;
            }
        }
        return ids;
    }();
    return !off.empty() && off.contains(hash);
}

const std::set<uint64_t> &ModelMeshes(int host) {
    static std::map<int, std::set<uint64_t>> known;
    const auto found = known.find(host);
    if (found != known.end()) return found->second;
    auto &models = known[host];
    std::set<int> scenes{host};
    for (const auto &link : TownLinks())
        if (link.Host == host) scenes.insert(link.Neighbour);
    std::map<uint64_t, int> seen;
    for (const int scene : scenes)
        if (const auto *meshes = LoadTownScene(scene)) {
            std::set<uint64_t> here;
            for (const auto &mesh : *meshes) here.insert(MeshName(mesh));
            for (const uint64_t name : here) ++seen[name];
        }
    for (const auto &[name, count] : seen)
        if (count >= 2) models.insert(name);
    if (!models.empty())
        std::fprintf(stderr, "TRIAEVUM_VR town: scene %d - %zu meshes are the same in two areas (actors' models): not drawn as a neighbour's\n",
                     host, models.size());
    return models;
}

// A neighbour of the scene is drawn as it is (its meshes read): its picture is not
bool TownHasNeighbours(int scene) {
    for (const auto &link : TownLinks())
        if (link.Host == scene && !link.Ground && !LinkPieces(link).empty()) return true;
    return false;
}

// Pieces of a scene taken out wherever it is drawn (as itself, or as a neighbour): one texture's
// triangles whose middles are inside a box (x0 x1 z0 z1, the scene's own frame)
struct TownDrop {
    int Scene;
    uint64_t Texture;
    std::array<float, 4> Box;
};
const std::vector<TownDrop> &TownDrops() {
    static const std::vector<TownDrop> drops = [] {
        std::vector<TownDrop> out;
        if (!TownFilled()) return out;
        // Fabric, wares and (in older exports) the counter are native draws.
        // Limit this to the blue counter. The red one uses the same artwork.
        if (kMarketMoves && TownOverrideOn() && std::filesystem::exists(TownOverridePath(27, ".twn")))
            for (const uint64_t texture : {0x33F941784ED4261FULL, 0x6BA7DADADA2216FBULL, 0xFBC5F2D040F5046FULL})
                out.push_back({32, texture, {144, 335, 391, 518.5F}});
        // The flower bed on its brick plinth at the foot of the Temple's steps, north side (x 587..662,
        // z -675..-510): it stands out into the steps from the Market's wooden fence, in the way of the
        // steps - its flowers, plinth and hedge, by day, night and ruined; and the Market's own flowers
        // on the stand-in there (x 995..1049)
        const std::array<float, 4> foot{580.0F, 670.0F, -700.0F, -500.0F};
        for (const int scene : {35, 36})
            for (const uint64_t texture : {0x03675F02AA5C7D51ULL, 0xC156010DD197645BULL, 0xF5039A877A2D606AULL})
                out.push_back({scene, texture, foot});
        out.push_back({37, 0x2A7E33C79741ABDAULL, foot});
        // ... and its soil (left alone, a bare earth block would stand at the foot of the steps)
        for (const int scene : {35, 36}) out.push_back({scene, 0x40483425F71A4123ULL, foot});
        out.push_back({37, 0x5F3722FDA6904F32ULL, foot});
        // ... the railing's west panel over the steps' south wall (made again, shorter: AddRailingEnd)
        for (const int scene : {35, 36}) out.push_back({scene, 0x534E301E9369DFAFULL, {280.0F, 600.0F, -320.0F, -312.0F}});
        out.push_back({37, 0x4260C0F18E4364A7ULL, {280.0F, 600.0F, -320.0F, -312.0F}});
        for (const int scene : {32, 33}) out.push_back({scene, 0x156D6ED826CC7C7DULL, {975.0F, 1065.0F, -780.0F, -550.0F}});
        // ... and the low brick wall the bed stood on, the Market's own (one upright quad across the road's end at x
        // 1000, z -953..-510, 72 high - behind the fence the fence hides it)
        out.push_back({32, 0x8B76CC9471D35A6AULL, {990.0F, 1010.0F, -1000.0F, -450.0F}});
        out.push_back({33, 0x48A490C994B5898CULL, {990.0F, 1010.0F, -1000.0F, -450.0F}});
        out.push_back({34, 0x9115463002C2E324ULL, {990.0F, 1015.0F, -1000.0F, -450.0F}});
        // The first span of the ruined Market's old pond edging starts at
        // x 1062, outside the courtyard replacement box (x 1120.1).
        out.push_back({34, 0x2A7E33C79741ABDAULL, {1062.0F, 1500.0F, -1612.0F, -1593.0F}});
        // The ruined Entrance's edit carries the ruined Market's own road strip (its stand-in for the passage, x -119..119)
        // on to z 2884, over the Entrance's yard and gate, where it lies on the Entrance's own paving: left out there
        out.push_back({kTownOverrideScene + 29, 0x8FDC772B2E8DD29BULL, {-200.0F, 200.0F, 2257.5F, 3000.0F}});
        return out;
    }();
    return drops;
}
bool TownDropped(int scene, uint64_t texture, float x, float z) {
    for (const auto &drop : TownDrops())
        if (drop.Scene == scene && drop.Texture == texture && x >= drop.Box[0] && x <= drop.Box[1] && z >= drop.Box[2] && z <= drop.Box[3])
            return true;
    return false;
}
bool TownDropsTexture(int scene, uint64_t texture) {
    for (const auto &drop : TownDrops())
        if (drop.Scene == scene && drop.Texture == texture) return true;
    return false;
}

// The host's own triangles inside a link's Hide boxes: not drawn (their indices folded onto one
// corner), worked out once per draw. Nor, where the town is joined, the game's haze over the land: a
// translucent sheet as wide as the world at the ground's height (the Market's), sky pale by day and
// deep blue by night - what lay past a street's end for the game's camera; here the land itself does,
// and the areas round it.
// The textures of a scene's pieces no host draw took (three passes in): where the scene is edited in Blender, the
// scene's own draws of those textures are left to the game - small translucent decals (glows, shade) whose fragment
// program no host draw has, or a strip tiled past any host's reach - rather than lost
std::map<int, std::set<uint64_t>> gTownUnhosted;

// The scene draw is one an edit in Blender replaces (its scene has an Override link; its texture neither on the edit's
// list of untouched draws nor among those left to the game for want of a host): the walls, beds and copies the code
// adds to it (AddTownPieces) are not added either - the edit has them as they were edited, moved or left out
bool TownDrawReplaced(const Oot3dPicaVulkanDrawPlan &plan, int scene) {
    if (plan.Textures.empty()) return false;
    bool edited = false;
    for (const auto &link : TownLinks()) edited = edited || (link.Host == scene && link.Override);
    if (!edited) return false;
    const uint64_t texture = plan.Textures.front().NativeContentHash;
    const auto native = gTownNative.find(scene);
    if (native != gTownNative.end() && native->second.contains(texture)) return false;
    const auto unhosted = gTownUnhosted.find(scene);
    return unhosted == gTownUnhosted.end() || !unhosted->second.contains(texture);
}

// The original child Market painted the castle hill on nine triangles. In the joined edit the
// hill is modelled in 3D. By day this draw also contains ground at the south gate, so its combined
// extent exceeds the 6000-unit limit for replacing an entire draw. At night the draw is explicitly
// kept in scene_33_native.txt. Leave all the other faces alone.
bool ReplacedCastleSlope(int scene, const Oot3dPicaVulkanDrawPlan &plan, std::span<const uint8_t> positions,
                         std::span<const uint8_t> indices, size_t &first) {
    constexpr uint64_t grass = 0xE613ED99107DCD40ULL;
    if ((scene != 32 && scene != 33) || plan.Textures.front().NativeContentHash != grass ||
        !plan.IndicesAre16Bit || plan.VertexCount != (scene == 32 ? 72U : 60U) ||
        indices.size() < 2U * plan.VertexCount)
        return false;
    first = scene == 32 ? 8U : 4U;
    // FNV-1a over the 27 indexed xyz positions (little-endian floats), identical by day and night.
    uint64_t fingerprint = 14695981039346656037ULL;
    for (size_t i = first * 3U; i < (first + 9U) * 3U; ++i) {
        uint16_t index;
        std::memcpy(&index, indices.data() + 2U * i, sizeof(index));
        const int64_t at = static_cast<int64_t>(index) + plan.BaseVertex;
        if (at < 0 || static_cast<size_t>(at) >= positions.size() / 12U) return false;
        for (const uint8_t byte : positions.subspan(static_cast<size_t>(at) * 12U, 12U))
            fingerprint = (fingerprint ^ byte) * 1099511628211ULL;
    }
    if (fingerprint != 0x59565FF1A30D0134ULL) return false;
    for (const auto &link : TownLinks())
        if (link.Host == scene && link.Override)
            for (const auto &piece : LinkPieces(link))
                if (piece.Mesh && piece.Mesh->Texture && piece.Mesh->Texture->Hash == grass &&
                    piece.Mesh->Indices.size() == 8064U && piece.Mesh->Vertices.size() == 3005U)
                    return true;
    return false;
}

void HideTownStandIns(Oot3dPicaVulkanDrawPlan &plan, int scene) {
    if (!RoomDraw(plan) || plan.Textures.empty()) return;
    const bool off = TownTextureOff(plan.Textures.front().NativeContentHash);
    const bool drops = TownDropsTexture(scene, plan.Textures.front().NativeContentHash);
    bool any = off || drops, joined = false, edited = false;
    for (const auto &link : TownLinks())
        any = any || (link.Host == scene && !link.Hide.empty()), joined = joined || link.Host == scene,
        edited = edited || (link.Host == scene && link.Override);
    if (edited) {
        const auto unhosted = gTownUnhosted.find(scene);
        if (unhosted != gTownUnhosted.end() && unhosted->second.contains(plan.Textures.front().NativeContentHash)) return;
    }
    any = any || edited;
    joined = joined && TownHasNeighbours(scene);
    if (!any && !joined) return;
    struct Folded {
        std::vector<uint32_t> Triangles;   // Index byte offsets
        // The draw's indices with those folded, made once for an index content and shared from then on
        std::shared_ptr<const std::vector<uint8_t>> Indices;
        uint64_t SourceVersion = 0U;
        bool All = false;   // every triangle of the draw: it draws nothing (VrNothingDrawn)
    };
    static std::map<std::tuple<int, uint64_t, uint32_t, uint32_t>, Folded> cache;
    const auto key = std::make_tuple(scene, plan.Textures.front().NativeContentHash, plan.VertexCount, plan.IndexPhysicalAddress);
    auto found = cache.find(key);
    if (found == cache.end()) {
        Folded folded;
        Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *bindings[4];
        if (TownLayout(plan, bindings, plan)) {
            const auto positions = bindings[0]->ResolvedBytes();
            const size_t count = positions.size() / 12U;
            const auto indices = plan.ResolvedIndexBytes();
            // Edited in Blender: the whole draw is in the edit - all of it out - but for the sky and the far haze, which
            // the edit leaves to the game: unlit, or wider than the town, as the export sorted them
            bool whole = false;
            const auto native = gTownNative.find(scene);
            if (edited && (native == gTownNative.end() || !native->second.contains(plan.Textures.front().NativeContentHash))) {
                const auto &floats = plan.VertexShader.Uniforms.Floats;
                const bool unlit = floats.size() > 82U && floats[82][0] <= 0.01F && floats[82][1] <= 0.01F && floats[82][2] <= 0.01F;
                float low[2] = {1.0e9F, 1.0e9F}, high[2] = {-1.0e9F, -1.0e9F};
                for (size_t v = 0; v < count; ++v) {
                    float p[3];
                    std::memcpy(p, positions.data() + v * 12U, 12U);
                    low[0] = std::min(low[0], p[0]), high[0] = std::max(high[0], p[0]);
                    low[1] = std::min(low[1], p[2]), high[1] = std::max(high[1], p[2]);
                }
                whole = !unlit && high[0] - low[0] <= 6000.0F && high[1] - low[1] <= 6000.0F;
            }
            // The two fences replace the original board and cap triangles that
            // straddle the street boundary. Native-only draws still bypass this path.
            const auto hash = plan.Textures.front().NativeContentHash;
            const bool entranceRail = (scene == 27 || scene == 28) &&
                                      (hash == 0x4445E994778FFB9FULL || hash == 0x6EFF58BEC75180B3ULL);
            const bool ruinedRail = scene == 29 &&
                                    (hash == 0x64F3AD73588AFED4ULL || hash == 0x8F5E1CC80E4BDE5CULL);
            const bool ownBoxes = whole && gTownOwnBoxes.contains(scene);
            size_t firstSlope = 0;
            const bool slope = !whole && edited && ReplacedCastleSlope(scene, plan, positions, indices, firstSlope);
            for (size_t i = 0; i + 6U <= indices.size() && i / 2U + 3U <= plan.VertexCount; i += 6U) {
                if ((whole && !ownBoxes) || (slope && i >= firstSlope * 6U && i < (firstSlope + 9U) * 6U)) {
                    folded.Triangles.push_back(static_cast<uint32_t>(i));
                    continue;
                }
                uint16_t t[3];
                std::memcpy(t, indices.data() + i, sizeof(t));
                // Folded unless the triangle reaches into one of the area's own boxes
                if (ownBoxes) {
                    float low[2] = {1.0e9F, 1.0e9F}, high[2] = {-1.0e9F, -1.0e9F};
                    bool valid = true;
                    for (uint16_t index : t) {
                        const auto at = static_cast<size_t>(static_cast<int>(index) + plan.BaseVertex);
                        if (at >= count) {
                            valid = false;
                            break;
                        }
                        float p[3];
                        std::memcpy(p, positions.data() + at * 12U, 12U);
                        low[0] = std::min(low[0], p[0]), high[0] = std::max(high[0], p[0]);
                        low[1] = std::min(low[1], p[2]), high[1] = std::max(high[1], p[2]);
                    }
                    const bool childBoard = entranceRail && ((low[0] >= -193.6F && high[0] <= -183.4F) ||
                                                              (low[0] >= 177.8F && high[0] <= 188.1F));
                    const bool adultBoard = ruinedRail && ((low[0] >= -198.5F && high[0] <= -178.0F) ||
                                                           (low[0] >= 172.0F && high[0] <= 199.1F));
                    const bool bedFence = (childBoard || adultBoard) && low[1] >= 2246.25F && high[1] <= 2554.65F;
                    if (!valid || bedFence || !TownInOwnBox(scene, low, high))
                        folded.Triangles.push_back(static_cast<uint32_t>(i));
                    continue;
                }
                bool inside = true;
                float low[2] = {1.0e9F, 1.0e9F}, high[2] = {-1.0e9F, -1.0e9F};
                for (uint16_t index : t) {
                    const size_t at = static_cast<size_t>(static_cast<int>(index) + plan.BaseVertex);
                    if (at >= count) {
                        inside = false;
                        low[0] = high[0] = 0.0F;
                        break;
                    }
                    float p[3];
                    std::memcpy(p, positions.data() + at * 12U, 12U);
                    low[0] = std::min(low[0], p[0]), high[0] = std::max(high[0], p[0]);
                    low[1] = std::min(low[1], p[2]), high[1] = std::max(high[1], p[2]);
                    bool in = false;
                    for (const auto &link : TownLinks())
                        if (link.Host == scene)
                            for (const auto &box : link.Hide)
                                in = in || (p[0] >= box[0] && p[0] <= box[1] && p[2] >= box[2] && p[2] <= box[3] && p[1] > link.HideYMin);
                    inside = inside && in;
                }
                // The haze stays: it is also what lies under the fountain's water - with the land under it, it
                // tints the ground past the streets instead of hanging over nothing
                const bool haze = false && joined && (high[0] - low[0] > 10000.0F || high[1] - low[1] > 10000.0F);
                if (drops && !inside && high[0] >= low[0]) {
                    float middle[3] = {};
                    for (uint16_t index : t) {
                        float q[3];
                        std::memcpy(q, positions.data() + static_cast<size_t>(static_cast<int>(index) + plan.BaseVertex) * 12U, 12U);
                        for (int k = 0; k < 3; ++k) middle[k] += q[k] / 3.0F;
                    }
                    inside = TownDropped(scene, plan.Textures.front().NativeContentHash, middle[0], middle[2]);
                }
                if (inside || haze || off) folded.Triangles.push_back(static_cast<uint32_t>(i));
            }
            const size_t triangles = std::min(indices.size() / 6U, static_cast<size_t>(plan.VertexCount / 3U));
            folded.All = triangles != 0U && folded.Triangles.size() == triangles && plan.VertexCount == triangles * 3U &&
                         plan.IndicesAre16Bit;
        }
        found = cache.emplace(key, std::move(folded)).first;
    }
    if (found->second.Triangles.empty()) return;
    auto &folded = found->second;
    // A draw whose indices or geometry have no version is folded each frame
    const bool versioned = plan.IndexContentVersionAvailable && plan.GeometryIdentityAvailable && TownGeometryIds();
    if (!versioned || folded.Indices == nullptr || folded.SourceVersion != plan.IndexContentVersion) {
        const auto source = plan.ResolvedIndexBytes();
        auto bytes = std::make_shared<std::vector<uint8_t>>(source.begin(), source.end());
        for (uint32_t at : folded.Triangles)
            if (at + 6U <= bytes->size()) {
                std::memcpy(bytes->data() + at + 2U, bytes->data() + at, 2U);
                std::memcpy(bytes->data() + at + 4U, bytes->data() + at, 2U);
            }
        folded.Indices = std::move(bytes);
        folded.SourceVersion = plan.IndexContentVersion;
    }
    plan.IndexBytes.clear();
    plan.SharedIndexBytes = folded.Indices;
    plan.VrNothingDrawn = folded.All;
    if (versioned) {
        // An identity of its own: another geometry than the game's draw of that identity
        plan.IndexContentVersion = TownGeometryId(plan.IndexContentVersion, 3U, static_cast<uint64_t>(scene));
        plan.GeometryIdentity = TownGeometryId(plan.GeometryIdentity, 3U, static_cast<uint64_t>(scene));
    } else {
        plan.IndexContentVersion = 0U;
        plan.IndexContentVersionAvailable = false;
        plan.GeometryIdentityAvailable = false;
    }
}

// TRIAEVUM_VR_TOWN_EXPORT=1: the area as this scene draws it, once, to data/vr_town/export/scene_<n>.twx,
// with everything needed to edit it in Blender - its own room meshes (each triangle marked: drawn, a
// stand-in its links hide, or one the town drops) and every link's pieces as placed and cut in its frame
// (the neighbours, the Temple's other half, the houses, the walls and land made in code), with their
// textures. tools/town/twn_to_gltf.py makes a glTF of it for Blender.
constexpr uint32_t kTownExportMagic = 0x31585754U;   // "TWX1"
void ExportTownComposition(int scene) {
    static const bool wanted = std::getenv("TRIAEVUM_VR_TOWN_EXPORT") != nullptr;
    static std::set<int> done;
    if (!wanted || done.contains(scene)) return;
    done.insert(scene);
    static_assert(sizeof(MeshVertex) == 28U);
    const auto *own = LoadTownScene(scene);
    std::vector<const TownTexture *> textures;
    const auto textureOf = [&](const TownTexture *texture) {
        const auto at = std::find(textures.begin(), textures.end(), texture);
        if (at != textures.end()) return static_cast<uint32_t>(at - textures.begin());
        textures.push_back(texture);
        return static_cast<uint32_t>(textures.size() - 1U);
    };
    // Its pieces gathered first: their textures, each once, go before them
    struct Out {
        const TownMesh *Mesh;
        std::vector<MeshVertex> Vertices;
        std::vector<uint32_t> Indices;
        std::vector<uint8_t> Marks;
    };
    struct Group {
        uint8_t Kind;   // 0 the scene's own, 1 a link's
        int32_t Link, Neighbour;
        uint8_t Flags;  // 1 land, 2 a wall made, 4 mirrored, 8 walls only, 16 its own half left out, 32 places
        float Tint[3];
        std::vector<Out> Meshes;
    };
    std::vector<Group> groups;
    size_t hidden = 0U, triangles = 0U;
    if (own != nullptr) {
        Group group{0U, -1, scene, 0U, {1.0F, 1.0F, 1.0F}, {}};
        for (const auto &mesh : *own) {
            Out out{&mesh, mesh.Vertices, mesh.Indices, {}};
            const bool drops = mesh.Texture != nullptr && TownDropsTexture(scene, mesh.Texture->Hash);
            for (size_t i = 0; i + 3U <= mesh.Indices.size(); i += 3U) {
                bool inside = true;
                float middle[3] = {};
                for (size_t k = 0; k < 3U; ++k) {
                    const auto &p = mesh.Vertices[mesh.Indices[i + k]].Position;
                    bool in = false;
                    for (const auto &link : TownLinks())
                        if (link.Host == scene)
                            for (const auto &box : link.Hide)
                                in = in || (p[0] >= box[0] && p[0] <= box[1] && p[2] >= box[2] && p[2] <= box[3] && p[1] > link.HideYMin);
                    inside = inside && in;
                    for (int c = 0; c < 3; ++c) middle[c] += p[c] / 3.0F;
                }
                const bool dropped = !inside && drops && TownDropped(scene, mesh.Texture->Hash, middle[0], middle[2]);
                out.Marks.push_back(inside ? 1U : dropped ? 2U : 0U);
                hidden += (inside || dropped) ? 1U : 0U;
            }
            triangles += out.Marks.size();
            group.Meshes.push_back(std::move(out));
        }
        groups.push_back(std::move(group));
    }
    const auto &links = TownLinks();
    for (size_t l = 0; l < links.size(); ++l) {
        const TownLink &link = links[l];
        if (link.Host != scene) continue;
        const auto &pieces = LinkPieces(link);
        if (pieces.empty()) continue;
        Group group{1U, static_cast<int32_t>(l), link.Neighbour,
                    static_cast<uint8_t>((link.Ground ? 1U : 0U) | (link.Fill ? 2U : 0U) | (link.Mirror ? 4U : 0U) | (link.Walls ? 8U : 0U) |
                                         (link.Missing ? 16U : 0U) | (!link.Places.empty() ? 32U : 0U)),
                    {link.Tint[0], link.Tint[1], link.Tint[2]}, {}};
        for (const auto &piece : pieces) {
            if (piece.Mesh == nullptr || piece.Indices == nullptr) continue;
            Out out{piece.Mesh, piece.Vertices, {}, {}};
            const auto &bytes = *piece.Indices;
            for (size_t i = 0; i + 2U <= bytes.size() && i / 2U < piece.IndexCount; i += 2U)
                out.Indices.push_back(static_cast<uint32_t>(bytes[i] | (bytes[i + 1U] << 8U)));
            out.Indices.resize(out.Indices.size() / 3U * 3U);
            out.Marks.assign(out.Indices.size() / 3U, 0U);
            triangles += out.Marks.size();
            group.Meshes.push_back(std::move(out));
        }
        groups.push_back(std::move(group));
    }
    for (const auto &group : groups)
        for (const auto &mesh : group.Meshes) textureOf(mesh.Mesh->Texture.get());
    std::error_code ignored;
    const std::string directory = Fast::Vr::DataDirectory() + "/vr_town/export";
    std::filesystem::create_directories(directory, ignored);
    const std::string path = directory + "/scene_" + std::to_string(scene) + ".twx";
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::fprintf(stderr, "TRIAEVUM_VR town export: cannot write %s\n", path.c_str());
        return;
    }
    Put(out, kTownExportMagic);
    Put(out, static_cast<int32_t>(scene));
    Put(out, static_cast<uint32_t>(textures.size()));
    for (const TownTexture *texture : textures) {   // As a .twn file's
        const auto &s = texture->State;
        Put(out, texture->Hash), Put(out, texture->BaseHash);
        Put(out, s.Width), Put(out, s.Height), Put(out, s.Format), Put(out, s.Type), Put(out, s.WrapS), Put(out, s.WrapT);
        Put(out, static_cast<uint8_t>(s.MinLinear)), Put(out, static_cast<uint8_t>(s.MagLinear));
        Put(out, static_cast<uint8_t>(s.MipLinear)), Put(out, s.LodBiasRaw), Put(out, s.MinMipLevel), Put(out, s.MaxMipLevel);
        Put(out, static_cast<uint32_t>(texture->Bytes->size()));
        out.write(reinterpret_cast<const char *>(texture->Bytes->data()), static_cast<std::streamsize>(texture->Bytes->size()));
    }
    Put(out, static_cast<uint32_t>(groups.size()));
    for (const auto &group : groups) {
        Put(out, group.Kind), Put(out, group.Link), Put(out, group.Neighbour), Put(out, group.Flags), Put(out, group.Tint);
        Put(out, static_cast<uint32_t>(group.Meshes.size()));
        for (const auto &mesh : group.Meshes) {
            Put(out, textureOf(mesh.Mesh->Texture.get())), Put(out, mesh.Mesh->FragmentKey), Put(out, mesh.Mesh->Cull),
                Put(out, mesh.Mesh->Class), Put(out, mesh.Mesh->Light);
            Put(out, static_cast<uint32_t>(mesh.Vertices.size())), Put(out, static_cast<uint32_t>(mesh.Indices.size()));
            out.write(reinterpret_cast<const char *>(mesh.Vertices.data()), static_cast<std::streamsize>(mesh.Vertices.size() * sizeof(MeshVertex)));
            out.write(reinterpret_cast<const char *>(mesh.Indices.data()), static_cast<std::streamsize>(mesh.Indices.size() * sizeof(uint32_t)));
            out.write(reinterpret_cast<const char *>(mesh.Marks.data()), static_cast<std::streamsize>(mesh.Marks.size()));
        }
    }
    std::fprintf(stderr, "TRIAEVUM_VR town export: scene %d - %zu groups, %zu textures, %zu triangles (%zu of its own hidden) to %s\n",
                 scene, groups.size(), textures.size(), triangles, hidden, path.c_str());
}

// Whether the draw's scale c91.x is for nothing but its first texture coordinate
bool TexcoordRescalable(const Oot3dPicaVulkanDrawPlan &plan) {
    static std::map<uint64_t, bool> byProgram;
    const auto known = byProgram.find(plan.VertexShader.StateKey);
    if (known != byProgram.end()) return known->second;
    const std::string_view source = plan.ResolvedVertexShaderSource();
    const auto count = [&](std::string_view what) {
        size_t n = 0U;
        for (size_t at = source.find(what); at != std::string_view::npos; at = source.find(what, at + 1U)) ++n;
        return n;
    };
    const size_t uses = count("f[91].x"), forUv = count("f[91].xxxx, pica_input3.");
    return byProgram.emplace(plan.VertexShader.StateKey, uses != 0U && uses == forUv).first->second;
}

// This scene draw as the host of its neighbours' pieces: up to its free submission ids, each piece
// once a pass (a pass begins when the scene's first host comes round again). A piece goes to a host
// of its own fragment program (its combiner and alpha test are the host's) - or, the scene having
// none, one of its class (blended, alpha tested); its texture, culling, blending and depth are its own.
void AddTownNeighbours(const Oot3dPicaVulkanDrawPlan &plan, int scene, uint64_t used,
                       std::vector<Oot3dPicaVulkanDrawPlan> &extra) {
    struct SceneState {
        std::vector<const LinkPiece *> Pieces;
        std::vector<uint8_t> Drawn;                      // this pass
        std::vector<uint8_t> Left;                       // ... and not at all in the last one
        std::set<uint64_t> Programs;                     // the hosts' fragment programs seen
        std::map<uint64_t, std::pair<uint8_t, uint64_t>> Use;   // ... each one's class and indices drawn (first pass)
        uint64_t MostPlain = 0U, MostTested = 0U;
        std::tuple<uint64_t, uint32_t, uint32_t> First{};
        bool HaveFirst = false;
        uint32_t Since = 0U, Length = 0U;                // host draws this pass, and in the last whole one
        uint64_t Passes = 0U;
        std::set<const LinkPiece *> Reported;
        // TRIAEVUM_VR_TOWN_EXPORT: the vertex program's switches each was drawn with - bit 5 its vertex colours
        // used, bit 9 its lights - the scene's own draws by texture, the pieces by the host that took them
        std::map<uint64_t, std::set<uint32_t>> OwnMasks;
        std::map<const LinkPiece *, uint32_t> PieceMasks;
        // The order hosts take pieces in: the widest texture coordinates first - they fit only the hosts of the
        // widest reach, which the rest would otherwise fill first
        std::vector<size_t> Order;
    };
    static std::map<int, SceneState> states;
    static int lastScene = -1;
    static bool fresh = false;
    if (scene != lastScene) lastScene = scene, fresh = true;   // Any other scene between: the area begins again
    bool linked = false;
    for (const auto &link : TownLinks()) linked = linked || link.Host == scene;
    if (!linked || !RoomDraw(plan) || plan.Textures.size() != 1U) return;
    // TRIAEVUM_VR_TOWN_EXPORT=1: each fragment program the scene's room draws use, once - its source, its vertex
    // program's and their uniforms - so the Blender model's materials can do as the game does
    static const bool exporting = std::getenv("TRIAEVUM_VR_TOWN_EXPORT") != nullptr;
    if (exporting) {
        static std::set<std::pair<int, uint64_t>> written;
        if (written.insert({scene, plan.FragmentShader.StateKey}).second) {
            char name[96];
            std::snprintf(name, sizeof(name), "/vr_town/export/program_%d_%016llX.txt", scene,
                          static_cast<unsigned long long>(plan.FragmentShader.StateKey));
            std::ofstream file(Fast::Vr::DataDirectory() + name, std::ios::trunc);
            file << "// texture " << std::hex << plan.Textures.front().NativeContentHash << std::dec << ", class "
                 << static_cast<int>(FragmentClass(plan)) << "\n// vertex float uniforms:\n";
            const auto &floats = plan.VertexShader.Uniforms.Floats;
            for (size_t i = 0; i < floats.size(); ++i)
                file << "//  c" << i << " " << floats[i][0] << " " << floats[i][1] << " " << floats[i][2] << " " << floats[i][3] << "\n";
            const auto &u = plan.FragmentShader.Uniforms;
            file << "// tev constants:";
            for (const auto &c : u.TevConstants) file << " (" << c[0] << " " << c[1] << " " << c[2] << " " << c[3] << ")";
            file << "\n// combiner buffer colour: " << u.CombinerBufferColor[0] << " " << u.CombinerBufferColor[1] << " "
                 << u.CombinerBufferColor[2] << " " << u.CombinerBufferColor[3] << ", alpha reference " << u.AlphaReference
                 << "\n// ---- vertex program ----\n" << plan.ResolvedVertexShaderSource()
                 << "\n// ---- fragment program ----\n" << plan.ResolvedFragmentShaderSource() << "\n";
        }
    }
    auto &state = states[scene];
    if (exporting) state.OwnMasks[plan.Textures.front().NativeContentHash].insert(plan.VertexShader.Uniforms.BooleanMask);
    if (fresh) {
        fresh = false;
        state.Since = state.Length = 0U;
        state.Pieces.clear();
        for (const auto &link : TownLinks())
            if (link.Host == scene)
                for (const auto &piece : LinkPieces(link)) state.Pieces.push_back(&piece);
        state.Order.resize(state.Pieces.size());
        for (size_t i = 0; i < state.Order.size(); ++i) state.Order[i] = i;
        std::stable_sort(state.Order.begin(), state.Order.end(),
                         [&](size_t a, size_t b) { return state.Pieces[a]->Extent > state.Pieces[b]->Extent; });
        ExportTownComposition(scene);
        state.Drawn.assign(state.Pieces.size(), 0U);
        state.Left.assign(state.Pieces.size(), 0U);
        state.HaveFirst = false;
    }
    if (state.Pieces.empty()) return;
    const auto &floats = plan.VertexShader.Uniforms.Floats;
    if (floats.size() <= kUniformTexcoordScale) return;
    const float scale = floats[kUniformTexcoordScale][0];
    const auto &rowS = floats[kUniformTexcoordRowS], &rowT = floats[kUniformTexcoordRowT];
    const float determinant = rowS[0] * rowT[1] - rowS[1] * rowT[0];
    if (!(scale > 0.0F) || std::fabs(determinant) < 1.0e-6F) return;
    // A host uses the town layout with no extra per-vertex streams. The night
    // windows in the Market and its entrance use one fixed colour per draw.
    // Keep that binding on the shell, only for the same blended window material.
    bool fixedWindowColour = false;
    {
        Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *check[4];
        auto &probe = const_cast<Oot3dPicaVulkanDrawPlan &>(plan);   // Read only: TownLayout wants its bindings' addresses
        if (!TownLayout(plan, check, probe)) return;
        if (check[2] == nullptr) {
            if ((scene != 28 && scene != 33) || plan.Textures.front().NativeContentHash != 0x56B840A550B62E97ULL ||
                plan.FragmentShader.StateKey != 0x0475931183E535D8ULL || FragmentClass(plan) != 1U)
                return;
            fixedWindowColour = true;
        }
        for (const auto &b : plan.VertexBindings)
            if (b.InputRate == Oot3dNativeGame::Oot3dPicaVertexInputRate::PerVertex &&
                std::none_of(std::begin(check), std::end(check), [&](const auto *own) { return own == &b; }))
                return;
    }
    const auto key = std::make_tuple(plan.Textures.front().NativeContentHash, plan.VertexCount, plan.IndexPhysicalAddress);
    if (!state.HaveFirst) {
        state.First = key;
        state.HaveFirst = true;
    } else if (key == state.First || state.Since > state.Length * 2U + 60U) {
        // A pass: its first host again - or, that one no longer drawn, as many hosts again as two passes
        if (key == state.First) state.Length = state.Since;
        state.First = key;
        state.Since = 0U;
        // Once, three passes in: the pieces no host took - no draw of their fragment program or class,
        // or their texture coordinates past every such host's reach
        if (state.Passes == 3U) {
            size_t left = 0U;
            for (size_t i = 0; i < state.Pieces.size(); ++i) {
                if (state.Drawn[i] != 0U) continue;
                const LinkPiece &piece = *state.Pieces[i];
                gTownUnhosted[scene].insert(piece.Mesh->Texture->Hash);
                if (++left <= 24U)
                    std::fprintf(stderr, "TRIAEVUM_VR town: scene %d - no host for a neighbour's piece: %u indices, texture 0x%016llX, "
                                         "program 0x%016llX (%s here), class %u, texture coordinates to %.1f\n", scene,
                                 piece.IndexCount, static_cast<unsigned long long>(piece.Mesh->Texture->Hash),
                                 static_cast<unsigned long long>(piece.Mesh->FragmentKey),
                                 state.Programs.contains(piece.Mesh->FragmentKey) ? "used" : "not used",
                                 static_cast<unsigned>(piece.Mesh->Class), piece.Extent);
            }
            std::fprintf(stderr, "TRIAEVUM_VR town: scene %d - %zu of %zu neighbour pieces drawn a pass (%zu fragment programs here)\n",
                         scene, state.Pieces.size() - left, state.Pieces.size(), state.Programs.size());
        }
        // Exporting: the switches seen so far - again every few seconds, more of the scene drawn as it turns
        if (exporting && state.Passes % 240U == 3U) {
                std::ofstream file(Fast::Vr::DataDirectory() + "/vr_town/export/scene_" + std::to_string(scene) + "_switches.txt",
                                   std::ios::trunc);
                file << "# the vertex program's switches (hex; bit 5: vertex colours used, bit 9: lit) each draw had\n";
                for (const auto &[texture, masks] : state.OwnMasks)
                    for (const uint32_t mask : masks) file << "own " << std::hex << texture << " " << mask << std::dec << "\n";
                const auto &links = TownLinks();
                for (size_t l = 0; l < links.size(); ++l) {
                    if (links[l].Host != scene) continue;
                    const auto &pieces = LinkPieces(links[l]);
                    for (size_t p = 0; p < pieces.size(); ++p) {
                        const auto found = state.PieceMasks.find(&pieces[p]);
                        file << "piece " << l << " " << p << " "
                             << (found == state.PieceMasks.end() ? std::string("-") : ([&] {
                                    char text[16];
                                    std::snprintf(text, sizeof(text), "%x", found->second);
                                    return std::string(text);
                                })())
                             << "\n";
                    }
                }
                std::fprintf(stderr, "TRIAEVUM_VR town export: scene %d's draw switches written\n", scene);
        }
        // Tests: TRIAEVUM_VR_TOWN_HOST_TRACE=1 - every 120 passes, the pieces the last pass drew no host for
        if (static const bool trace = std::getenv("TRIAEVUM_VR_TOWN_HOST_TRACE") != nullptr; trace && state.Passes % 120U == 5U) {
            std::string missing;
            size_t count = 0U;
            for (size_t i = 0; i < state.Pieces.size(); ++i)
                if (state.Drawn[i] == 0U) {
                    ++count;
                    char text[48];
                    std::snprintf(text, sizeof(text), " %016llX(%u)", static_cast<unsigned long long>(state.Pieces[i]->Mesh->Texture->Hash),
                                  state.Pieces[i]->IndexCount / 3U);
                    if (count <= 8U) missing += text;
                }
            std::fprintf(stderr, "TRIAEVUM_VR town hosts: scene %d pass %llu - %zu of %zu pieces undrawn%s\n", scene,
                         static_cast<unsigned long long>(state.Passes), count, state.Pieces.size(), missing.c_str());
        }
        // Left: 1 after a pass with no host, 2 after two. A piece a stand-in host drew (Drawn 2) keeps its count and
        // goes to a stand-in again next pass; reset to 0 it would be left out every other pass (a flicker)
        for (size_t i = 0; i < state.Pieces.size(); ++i)
            state.Left[i] = state.Drawn[i] == 0U   ? static_cast<uint8_t>(std::min(state.Left[i] + 1, 2))
                            : state.Drawn[i] == 2U ? std::max<uint8_t>(state.Left[i], 1U)
                            : state.Left[i] >= 2U  ? 2U
                                                   : 0U;
        std::fill(state.Drawn.begin(), state.Drawn.end(), static_cast<uint8_t>(0U));
        ++state.Passes;
    }
    ++state.Since;
    const uint64_t program = plan.FragmentShader.StateKey;
    state.Programs.insert(program);
    const uint8_t hostClass = FragmentClass(plan);
    // The first pass counts what each of the scene's programs draws: its most used plain one and its
    // most used alpha tested one take the neighbours' pieces whose own program the scene has not
    if (state.Passes == 0U) {
        auto &use = state.Use[program];
        use.first = hostClass;
        use.second += plan.VertexCount;
        uint64_t plain = 0U, tested = 0U;
        for (const auto &[key2, used] : state.Use) {
            if ((used.first & 4U) == 0U) continue;   // A translucent program stands in for nothing
            uint64_t &most = (used.first & 2U) != 0U ? tested : plain;
            uint64_t &which = (used.first & 2U) != 0U ? state.MostTested : state.MostPlain;
            if (used.second > most) most = used.second, which = key2;
        }
    }
    // The largest texture coordinate this host's s16 coordinates reach
    const float reach = 32767.0F * scale * std::min(std::fabs(determinant) / std::max({std::fabs(rowS[0]), std::fabs(rowS[1]),
                                                                                        std::fabs(rowT[0]), std::fabs(rowT[1]),
                                                                                        1.0e-6F}), 1.0e6F);
    // A piece past that reach (a strip tiled further than any of the host's own triangles: the edit's pieces gather
    // a texture's meshes from the whole town) can still go to it with a scale of its own: the copy's c91.x raised to
    // reach it. Only where the host's vertex program uses c91.x for nothing but the first texture coordinate.
    const bool rescalable = TexcoordRescalable(plan);
    // The largest of a piece's coordinates once in this host's own terms: its texture matrix can have an offset, too
    const auto rawMost = [&](const LinkPiece &piece) {
        float most = 0.0F;
        for (const auto &vertex : piece.Vertices) {
            const float s = vertex.St[0] - rowS[3], t = vertex.St[1] - rowT[3];
            most = std::max({most, std::fabs((s * rowT[1] - t * rowS[1]) / determinant), std::fabs((rowS[0] * t - rowT[0] * s) / determinant)});
        }
        return most;
    };
    // In steps of 1/64: the light turns with the day, and each new value is a new set of colours for every
    // piece - made again here and packed again by the renderer. The pieces' colours are 8 bits.
    const auto lightStep = [](float value) { return std::round(value * 64.0F) / 64.0F; };
    const float hostLight[3] = {floats.size() > 82U ? lightStep(floats[82][0]) : 1.0F,
                                floats.size() > 82U ? lightStep(floats[82][1]) : 1.0F,
                                floats.size() > 82U ? lightStep(floats[82][2]) : 1.0F};
    // The whole field's: its meshes were read at noon, so by how far its light is from noon's
    const FieldLight field = FieldLightNow(scene == 29);
    float fieldTurn[3];
    for (size_t c = 0; c < 3U; ++c)
        fieldTurn[c] = lightStep(field.Ambient[c] / FieldLightNoon().Ambient[c]);
    // A piece goes to this host if it is of its fragment program and its kind (blended, alpha tested,
    // its depth written: the host's blending is the piece's) and its texture coordinates are within
    // this host's reach. A solid piece no such host took in the whole of the last pass - the scene has
    // none of its program, or theirs had no room, or no reach - goes to the scene's most used program
    // of its kind (plain, or alpha tested); a translucent one (a shadow, a glow) is then left out.
    const auto wanted = [&](size_t i) {
        if (state.Drawn[i] != 0U) return 0;
        const LinkPiece &piece = *state.Pieces[i];
        const TownMesh &mesh = *piece.Mesh;
        if (TownTextureOff(mesh.Texture->Hash)) return 0;
        if (!rescalable && PieceExtent(piece) > reach) return 0;
        if (fixedWindowColour)
            return mesh.Texture->Hash == plan.Textures.front().NativeContentHash &&
                   mesh.FragmentKey == program && mesh.Class == hostClass ? 1 : 0;
        if (mesh.FragmentKey == program && mesh.Class == hostClass) return 1;
        // (open land's water - a Wide link's translucent piece below the ground - on any blended host, every pass: the
        // scene's own water draws have two textures and take no pieces, its blended foliage does; waiting for a pass
        // without it, as the stand-ins below do, drew it every other pass. The land's own blended overlays - light on
        // the hilltops - drew as hard bright triangles on such a host: left out)
        if ((mesh.Class & 4U) == 0U && piece.NoFog && gMoatJoined.contains(scene)) return 0;   // (drawn with the scene's own)
        if ((mesh.Class & 4U) == 0U && piece.NoFog && piece.Underground) return (hostClass & 1U) != 0U ? 2 : 0;
        if (state.Passes < 1U || state.Left[i] == 0U) return 0;
        if ((mesh.Class & 4U) == 0U) return 0;
        const uint64_t standIn = (mesh.Class & 2U) != 0U && state.MostTested != 0U ? state.MostTested : state.MostPlain;
        if (program == standIn) return 2;
        // Two passes with no room or reach there either: any solid host of its kind
        return state.Left[i] >= 2U && hostClass == mesh.Class ? 2 : 0;
    };
    bool any = false;
    for (size_t i = 0; i < state.Pieces.size() && !any; ++i) any = wanted(i) != 0;
    if (!any || used + 1U >= kTownDrawStep) return;
    // The shell: the host's draw with no vertices of its own
    Oot3dPicaVulkanDrawPlan shell = plan;
    Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *bindings[4];
    if (!TownLayout(shell, bindings, shell)) return;
    for (auto *binding : bindings)
        if (binding != nullptr) {
            binding->SharedBytes.reset();
            binding->Bytes.clear();
            binding->ContentVersion = 0U;
            binding->ContentVersionAvailable = false;
        }
    shell.SharedIndexBytes.reset();
    shell.IndexBytes.clear();
    // In the joined Market with the game's camera in the Temple courtyard: each piece as seen from there (CourtPieces)
    size_t courtZone = kCourtZones.size();
    if (plan.VrCourtWalls != 0U) {
        float eye[3]{};
        const bool known = Oot3dNativeGame::Oot3dPicaVulkanDrawCameraPosition(plan, eye);
        if (known) courtZone = CourtZoneAt(eye);
        // Tests: TRIAEVUM_VR_COURTYARD_TRACE=1 - now and then where the game's camera is for this
        if (static const bool trace = std::getenv("TRIAEVUM_VR_COURTYARD_TRACE") != nullptr; trace) {
            static auto last = std::chrono::steady_clock::now();
            if (std::chrono::steady_clock::now() - last > std::chrono::seconds(5)) {
                last = std::chrono::steady_clock::now();
                std::fprintf(stderr, "TRIAEVUM_VR courtyard trace: the game's camera %s %.1f %.1f %.1f - zone %d\n", known ? "at" : "not known",
                             eye[0], eye[1], eye[2], courtZone < kCourtZones.size() ? static_cast<int>(courtZone) : -1);
            }
        }
    }
    // What can be seen of each link's pieces from where the game's camera is (ZoneTable): the cell, once per link
    const void *zoneOwner = nullptr;
    const Oot3dNativeGame::VrZoneVisTable *zoneTable = nullptr;
    int zoneCell = -1;
    bool zoneEyeKnown = false, zoneEyeTried = false;
    float zoneEye[3] = {0.0F, 0.0F, 0.0F};
    static uint64_t zonePasses = 0U, zoneLeftOut = 0U, zoneKnownPasses = 0U;
    static auto zoneReported = std::chrono::steady_clock::now();
    uint32_t zoneLeftHere = 0U;
    uint64_t number = plan.SubmissionId + 1U + used;   // (a piece in parts takes more than one, of the same turn)
    for (size_t k = 0; k < state.Order.size() && used + 1U < kTownDrawStep; ++k) {
        const size_t i = state.Order[k];
        const int want = wanted(i);
        if (want == 0) continue;
        const LinkPiece &whole = *state.Pieces[i];
        const TownMesh &mesh = *whole.Mesh;
        const bool own = want == 1;
        const bool modelled = PieceAsModels(whole);
        const std::span<const LinkPiece> parts = modelled ? std::span<const LinkPiece>(*whole.Models->Parts.load(std::memory_order_acquire)) : std::span<const LinkPiece>(&whole, 1U);
        if (number + parts.size() > plan.SubmissionId + Oot3dNativeGame::kOot3dPicaSubmissionIdStep) continue;   // (the next host's)
        const CourtView *court = courtZone < whole.Views.size() ? &whole.Views[courtZone] : nullptr;
        if (court && !court->Indices) court = nullptr;
        if (court && court->IndexCount == 0U) {   // Nothing visible from this zone
            state.Drawn[i] = own ? 1U : 2U;
            continue;
        }
        if (whole.Owner != nullptr && whole.Owner != zoneOwner) {
            zoneOwner = whole.Owner;
            zoneTable = ZoneTable(*static_cast<const std::vector<LinkPiece> *>(whole.Owner), scene);
            zoneCell = -1;
            if (zoneTable != nullptr && zoneTable->Groups == static_cast<const std::vector<LinkPiece> *>(whole.Owner)->size()) {
                if (!zoneEyeTried) zoneEyeTried = true, zoneEyeKnown = Oot3dNativeGame::Oot3dPicaVulkanDrawCameraPosition(plan, zoneEye);
                if (zoneEyeKnown) zoneCell = zoneTable->CellAt(zoneEye[0], zoneEye[2]);
            }
        }
        const bool zoned = zoneCell >= 0 && whole.Owner == zoneOwner && zoneTable != nullptr;
        if (zoned && !zoneTable->GroupSeen(zoneCell, whole.Group)) {   // Behind solid geometry from all round here
            state.Drawn[i] = own ? 1U : 2U;
            ++zoneLeftHere;
            continue;
        }
        if (modelled) court = nullptr;   // (its parts are drawn whole)
        state.Drawn[i] = own ? 1U : 2U;
        ++used;
        for (const LinkPiece &piece : parts) {
            // Past the host's reach the copy has a scale of its own, reaching 5% beyond the piece's coordinates
            float pieceScale = piece.Extent > reach ? scale * piece.Extent * 1.05F / reach : scale;
            // Its colours for this host's light and its coordinates for this host's texture matrix: once each
            struct Encoded {
                std::shared_ptr<const std::vector<uint8_t>> Colours, Uvs;
                uint64_t Key = 0U;
                float Scale = 0.0F;
            };
            static std::map<const LinkPiece *, Encoded> encodedCache;   // The light turns with the day: no set kept per value
            float light[3] = {mesh.Light[0], mesh.Light[1], mesh.Light[2]};
            if (kWholeField && piece.NoFog)
                for (int c = 0; c < 3; ++c) light[c] *= fieldTurn[c];
            uint64_t encodeKey = 0xCBF29CE484222325ULL;
            for (const float value : {pieceScale, rowS[0], rowS[1], rowS[3], rowT[0], rowT[1], rowT[3], hostLight[0], hostLight[1], hostLight[2],
                                      light[0], light[1], light[2]}) {
                uint32_t bits = 0U;
                std::memcpy(&bits, &value, 4U);
                encodeKey = (encodeKey ^ bits) * 0x100000001B3ULL;
            }
            auto &encoded = encodedCache[&piece];
            if (encoded.Uvs == nullptr || encoded.Key != encodeKey) {
                encoded.Key = encodeKey;
                // (a model's are finer than a flat piece's: a host of coarse ones would round them away)
                if (const float least = rawMost(piece) * 1.01F / 32767.0F; rescalable && (least > pieceScale || (piece.Solid && least > 0.0F))) pieceScale = least;
                encoded.Scale = pieceScale;
                auto colours = std::make_shared<std::vector<uint8_t>>(piece.Vertices.size() * 4U);
                auto uvs = std::make_shared<std::vector<uint8_t>>(piece.Vertices.size() * 4U);
                for (size_t v = 0; v < piece.Vertices.size(); ++v) {
                    const auto &vertex = piece.Vertices[v];
                    for (int c = 0; c < 3; ++c)
                        (*colours)[v * 4U + static_cast<size_t>(c)] = static_cast<uint8_t>(std::clamp(
                            std::round(static_cast<float>(vertex.Colour[c]) * piece.Tint[c] *
                                       (light[c] > 0.01F && hostLight[c] > 0.01F ? light[c] / hostLight[c] : 1.0F)), 0.0F, 255.0F));
                    (*colours)[v * 4U + 3U] = vertex.Colour[3];
                    const float s = vertex.St[0] - rowS[3], t = vertex.St[1] - rowT[3];
                    const float a = (s * rowT[1] - t * rowS[1]) / determinant, b = (rowS[0] * t - rowT[0] * s) / determinant;
                    const int16_t raw[2] = {ClampUv(std::round(a / pieceScale)), ClampUv(std::round(b / pieceScale))};
                    std::memcpy(uvs->data() + v * 4U, raw, 4U);
                }
                encoded.Colours = std::move(colours), encoded.Uvs = std::move(uvs);
            }
            pieceScale = encoded.Scale;
            Oot3dPicaVulkanDrawPlan copy = shell;
            Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *own4[4];
            if (!TownLayout(copy, own4, copy)) continue;
            if (pieceScale != scale) copy.VertexShader.Uniforms.Floats[kUniformTexcoordScale][0] = pieceScale;
            own4[0]->SharedBytes = piece.Positions;
            if (own4[1] != nullptr) own4[1]->SharedBytes = piece.Normals;
            if (own4[2] != nullptr) own4[2]->SharedBytes = encoded.Colours;
            own4[3]->SharedBytes = encoded.Uvs;
            copy.SharedIndexBytes = court ? court->Indices : piece.Indices;
            copy.IndicesAre16Bit = true;
            // The piece's own identity; another one for each encoding of its colours and coordinates, so a host
            // that draws it otherwise does not make the renderer pack it again and again (and others for what is seen of
            // it from the courtyard)
            const uint64_t kind = court ? 6U + 2U * courtZone : 4U;
            copy.IndexContentVersion = TownGeometryId(reinterpret_cast<uintptr_t>(&piece), kind);
            copy.IndexContentVersionAvailable = true;
            copy.BaseVertex = 0;
            copy.VertexCount = court ? court->IndexCount : piece.IndexCount;
            copy.GeometryIdentity = TownGeometryId(reinterpret_cast<uintptr_t>(&piece), kind, encoded.Key);
            copy.GeometryContentVersion = 1U;
            copy.GeometryIdentityAvailable = TownGeometryIds();
            copy.IndexContentVersionAvailable = TownGeometryIds();
            copy.SubmissionId = number++;
            copy.Composition.TemporalIdentity = {};
            copy.Composition.GrowsNoGrass = piece.Solid || !(kWholeField && piece.NoFog);   // (grass on Hyrule Field's land, none in the town)
            // Its box: the eyes leave the piece out of a picture that cannot see it (Oot3dPicaVulkanDrawOutsideVrView)
            copy.VrNothingDrawn = false;   // The host's own triangles may all be folded; the piece's are not
            copy.VrBoundsAvailable = true;
            copy.VrSolid = piece.Solid;
            if (scene == 32 && !court) copy.VrMarket = piece.Clusters;
            std::copy(court ? court->Low : piece.Low, (court ? court->Low : piece.Low) + 3, copy.VrBoundsMin);
            std::copy(court ? court->High : piece.High, (court ? court->High : piece.High) + 3, copy.VrBoundsMax);
            if (zoned && !modelled) {   // ... and what can be seen of it from here: the box narrowed to that
                const int16_t *box = zoneTable->GroupBox(zoneCell, piece.Group);
                for (int a = 0; a < 3; ++a)
                    copy.VrBoundsMin[a] = std::max(copy.VrBoundsMin[a], static_cast<float>(box[a])),
                    copy.VrBoundsMax[a] = std::min(copy.VrBoundsMax[a], static_cast<float>(box[3 + a]));
                for (int a = 0; a < 3; ++a)
                    if (copy.VrBoundsMin[a] > copy.VrBoundsMax[a]) copy.VrBoundsMin[a] = copy.VrBoundsMax[a] = 0.5F * (copy.VrBoundsMin[a] + copy.VrBoundsMax[a]);
            }
            // The host projection already reflects the world. Town meshes carry the winding
            // captured in the standard game, independent of the host draw's current culling.
            using TownCull = Oot3dNativeGame::Oot3dPicaCullMode;
            auto cull = static_cast<TownCull>(mesh.Cull);
            // The Market (including its courtyard), entrances, alleys and added castle garden use this winding.
            if (((scene >= 27 && scene <= 34) || scene == 69) && VrWorldMirrored()) {
                if (cull == TownCull::KeepClockwise) cull = TownCull::KeepCounterClockwise;
                else if (cull == TownCull::KeepCounterClockwise) cull = TownCull::KeepClockwise;
            }
            copy.State.CullMode = piece.Solid ? SolidCull(cull) : cull;
            // (open land seen far off past the town: the host's fog is set for its own street and would hide it)
            if (piece.NoFog && !kWholeField)
                for (auto &entry : copy.FragmentShader.Uniforms.FogLut) entry = {1.0F, 0.0F};
            // (all of the field: its own haze)
            if (piece.NoFog && kWholeField) {
                SetHaze(copy, field.Near, field.Far);
                for (size_t c = 0; c < 3U; ++c) copy.FragmentShader.Uniforms.FogColor[c] = field.Haze[c];
            }
            auto &binding = copy.Textures.front();
            const bool enabled = binding.State.Enabled;
            binding.State = mesh.Texture->State;
            binding.State.Enabled = enabled;
            binding.State.PhysicalAddress = mesh.Texture->Address;
            binding.NativeBytes.clear();
            binding.SharedNativeBytes = mesh.Texture->Bytes;
            binding.NativeContentHash = mesh.Texture->Hash;
            binding.NativeBaseLevelContentHash = mesh.Texture->BaseHash;
            binding.NativeContentHashAvailable = binding.NativeBaseLevelContentHashAvailable = true;
            binding.CopyReferences.clear();
            state.PieceMasks[&whole] = plan.VertexShader.Uniforms.BooleanMask;
            if (state.Reported.insert(&whole).second && state.Reported.size() <= 12U)
                std::fprintf(stderr, "TRIAEVUM_VR town: scene %d - a neighbour's piece (%u indices, texture 0x%016llX) after the "
                                     "draw of texture 0x%016llX (%s)\n", scene, piece.IndexCount,
                             static_cast<unsigned long long>(mesh.Texture->Hash),
                             static_cast<unsigned long long>(plan.Textures.front().NativeContentHash),
                             own ? "its own fragment program" : "one of its class");
            extra.push_back(std::move(copy));
        }
    }
    // Every 10 s: the pieces left out as unseen from the eye's cell
    if (zoneOwner != nullptr) {
        ++zonePasses, zoneLeftOut += zoneLeftHere, zoneKnownPasses += zoneCell >= 0 ? 1U : 0U;
        if (std::chrono::steady_clock::now() - zoneReported >= std::chrono::seconds(10)) {
            zoneReported = std::chrono::steady_clock::now();
            std::fprintf(stderr, "TRIAEVUM_VR town zones (10 s): %.1f pieces a hosting pass left out as unseen from where the game's camera is "
                                 "(%llu passes, %llu in a cell with points; now at %.0f %.0f %.0f, cell %d)\n",
                         zonePasses != 0U ? static_cast<double>(zoneLeftOut) / static_cast<double>(zonePasses) : 0.0,
                         static_cast<unsigned long long>(zonePasses), static_cast<unsigned long long>(zoneKnownPasses), zoneEye[0], zoneEye[1],
                         zoneEye[2], zoneCell);
            zonePasses = zoneLeftOut = zoneKnownPasses = 0U;
        }
    }
}

// The moat. The Market Entrance has water only before its gate, a little lower than the field's; where the whole field
// is drawn that draw takes the field's water instead, so that all of it is one surface that moves as the street's does.
void JoinMoat(Oot3dPicaVulkanDrawPlan &plan, int scene) {
    if (!kWholeField || (scene != 27 && scene != 29) || !plan.Indexed || !plan.IndicesAre16Bit || plan.VertexCount != 6U ||
        plan.Textures.empty() || plan.Composition.NativeActorGeometry ||
        plan.Textures.front().NativeContentHash != (scene == 27 ? 0xE4552DD3D8778B0FULL : 0x55B3FD6BC0DB2335ULL))
        return;
    struct Joined {
        std::shared_ptr<const std::vector<uint8_t>> Positions, Normals, Colours, Uvs, Indices;
        uint32_t Count = 0U;
        float Finer = 1.0F;   // its texture coordinates are past 16 bits: held this many times coarser
        float Low[3] = {1.0e9F, 1.0e9F, 1.0e9F}, High[3] = {-1.0e9F, -1.0e9F, -1.0e9F};
    };
    static std::map<int, Joined> made;
    Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *bindings[4];
    auto &floats = plan.VertexShader.Uniforms.Floats;
    if (floats.size() <= kUniformTexcoordScale || !TownLayout(plan, bindings, plan)) return;
    auto found = made.find(scene);
    if (found == made.end()) {
        found = made.emplace(scene, Joined{}).first;
        Joined &moat = found->second;
        const auto *land = LoadTownScene(81);
        const auto indices = plan.SharedIndexBytes != nullptr ? std::span<const uint8_t>(*plan.SharedIndexBytes)
                                                              : std::span<const uint8_t>(plan.IndexBytes);
        if (land == nullptr || indices.size() < 6U) return;
        TownVertex own[3];
        const size_t held = bindings[0]->ResolvedBytes().size() / 12U;
        for (size_t v = 0; v < 3U; ++v) {
            uint16_t index = 0U;
            std::memcpy(&index, indices.data() + v * 2U, 2U);
            const int64_t at = static_cast<int64_t>(index) + plan.BaseVertex;
            if (at < 0 || static_cast<size_t>(at) >= held) return;
            own[v] = ReadTownVertex(bindings, static_cast<size_t>(at));
        }
        // Its texture coordinates as they run over the ground, from one of its two triangles
        const float ax = own[1].Position[0] - own[0].Position[0], az = own[1].Position[2] - own[0].Position[2];
        const float bx = own[2].Position[0] - own[0].Position[0], bz = own[2].Position[2] - own[0].Position[2];
        const float area = ax * bz - az * bx;
        if (std::fabs(area) < 1.0F) return;
        float alongX[2], alongZ[2];
        for (int c = 0; c < 2; ++c) {
            const float a = static_cast<float>(own[1].Uv[c] - own[0].Uv[c]), b = static_cast<float>(own[2].Uv[c] - own[0].Uv[c]);
            alongX[c] = (a * bz - b * az) / area, alongZ[c] = (b * ax - a * bx) / area;
        }
        std::vector<std::array<float, 3>> water;
        std::vector<std::array<float, 2>> coordinates;
        float reach = 1.0F;
        for (const auto &mesh : *land) {
            const bool low = std::all_of(mesh.Vertices.begin(), mesh.Vertices.end(), [](const auto &v) { return v.Position[1] < -20.0F; });
            if ((mesh.Class & 4U) != 0U || !low) continue;
            for (const uint32_t index : mesh.Indices) {
                const auto &from = mesh.Vertices[index].Position;
                const std::array<float, 3> at{from[0], from[1], from[2] + kFieldShiftZ};
                std::array<float, 2> uv;
                for (int c = 0; c < 2; ++c) {
                    uv[static_cast<size_t>(c)] = static_cast<float>(own[0].Uv[c]) + alongX[c] * (at[0] - own[0].Position[0]) +
                                                 alongZ[c] * (at[2] - own[0].Position[2]);
                    reach = std::max(reach, std::fabs(uv[static_cast<size_t>(c)]));
                }
                water.push_back(at), coordinates.push_back(uv);
            }
        }
        if (water.empty() || water.size() > 60000U) return;
        moat.Finer = std::max(1.0F, reach * 1.02F / 32767.0F);
        auto positions = std::make_shared<std::vector<uint8_t>>(water.size() * 12U);
        auto normals = std::make_shared<std::vector<uint8_t>>(water.size() * 3U);
        auto colours = std::make_shared<std::vector<uint8_t>>(water.size() * 4U);
        auto uvs = std::make_shared<std::vector<uint8_t>>(water.size() * 4U);
        auto order = std::make_shared<std::vector<uint8_t>>(water.size() * 2U);
        for (size_t v = 0; v < water.size(); ++v) {
            std::memcpy(positions->data() + v * 12U, water[v].data(), 12U);
            std::memcpy(normals->data() + v * 3U, own[0].Normal, 3U);
            std::memcpy(colours->data() + v * 4U, own[0].Colour, 4U);
            const int16_t raw[2] = {ClampUv(std::round(coordinates[v][0] / moat.Finer)), ClampUv(std::round(coordinates[v][1] / moat.Finer))};
            std::memcpy(uvs->data() + v * 4U, raw, 4U);
            const auto index = static_cast<uint16_t>(v);
            std::memcpy(order->data() + v * 2U, &index, 2U);
            for (size_t a = 0; a < 3U; ++a)
                moat.Low[a] = std::min(moat.Low[a], water[v][a]), moat.High[a] = std::max(moat.High[a], water[v][a]);
        }
        moat.Positions = std::move(positions), moat.Normals = std::move(normals), moat.Colours = std::move(colours);
        moat.Uvs = std::move(uvs), moat.Indices = std::move(order);
        moat.Count = static_cast<uint32_t>(water.size());
        std::fprintf(stderr, "TRIAEVUM_VR town: scene %d - the moat drawn with the field's water, %u triangles\n", scene, moat.Count / 3U);
    }
    const Joined &moat = found->second;
    if (moat.Count == 0U) return;
    const std::shared_ptr<const std::vector<uint8_t>> streams[4] = {moat.Positions, moat.Normals, moat.Colours, moat.Uvs};
    for (int i = 0; i < 4; ++i) {
        if (bindings[i] == nullptr) continue;
        bindings[i]->SharedBytes = streams[i];
        bindings[i]->Bytes.clear();
        bindings[i]->ContentVersion = 0U;
        bindings[i]->ContentVersionAvailable = false;
    }
    floats[kUniformTexcoordScale][0] *= moat.Finer;
    plan.SharedIndexBytes = moat.Indices;
    plan.IndexBytes.clear();
    plan.BaseVertex = 0;
    plan.VertexCount = moat.Count;
    plan.State.CullMode = Oot3dNativeGame::Oot3dPicaCullMode::KeepAll;
    const uint64_t kind = 0x4D4F4154ULL + static_cast<uint64_t>(scene);   // "MOAT"
    plan.IndexContentVersion = TownGeometryId(reinterpret_cast<uintptr_t>(&moat), kind);
    plan.GeometryIdentity = TownGeometryId(reinterpret_cast<uintptr_t>(&moat), kind, 1U);
    plan.GeometryContentVersion = 1U;
    plan.GeometryIdentityAvailable = plan.IndexContentVersionAvailable = TownGeometryIds();
    plan.VrNothingDrawn = false;
    plan.VrBoundsAvailable = true;
    std::copy(moat.Low, moat.Low + 3, plan.VrBoundsMin);
    std::copy(moat.High, moat.High + 3, plan.VrBoundsMax);
    const FieldLight field = FieldLightNow(scene == 29);
    SetHaze(plan, field.Near, field.Far);
    for (size_t c = 0; c < 3U; ++c) plan.FragmentShader.Uniforms.FogColor[c] = field.Haze[c];
    gMoatJoined.insert(scene);
}

} // namespace
bool VrTownRebuild() { return TownRebuildOn(); }
void StopVrTownModels() {
    Oot3dVrSolid::StopBuilding();
}

void ApplyVrTownSceneCommand(uint32_t pc, oot3d::recomp::a32::GuestState &state,
                             oot3d::recomp::a32::MemoryBus &memory) {
    // 0x0038A164: play +0x5C2C = cmd[4] the skybox, +0x31A8/9 = cmd[5] its config, +0x31B0 = cmd[6]
    // the light mode; 0x00381D18: +0x31A5..7 = cmd[4..6], the sky's and the sun and moon's disables
    const uint32_t play = state.r[1], command = state.r[2];   // r1 the play state, r2 the command
    uint16_t sceneBits = 0xFFFFU;
    uint8_t bytes[8] = {};
    (void)memory.Read16(play + 0x104U, &sceneBits);
    const int scene = static_cast<int16_t>(sceneBits);
    for (int i = 0; i < 8; ++i) (void)memory.Read8(command + static_cast<uint32_t>(i), &bytes[i]);
    // TRIAEVUM_VR_SKY_TRACE=1: every scene's sky commands as they load
    static const bool trace = std::getenv("TRIAEVUM_VR_SKY_TRACE") != nullptr;
    if (trace)
        std::fprintf(stderr, "TRIAEVUM_VR town: scene %d's %s command: %02X %02X %02X %02X  %02X %02X %02X %02X\n",
                     scene, pc == kSceneCommandSkyboxSettings ? "skybox settings" : "skybox disables", bytes[0],
                     bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7]);
    // The child Market Entrance (27 by day, 28 by night) has no sky (skybox 0: the 3DS's fixed camera
    // never looks up - black above its roofs in first person): the market's own, skybox 1 (as the
    // back alley's: the sky, its clouds, the sun and moon by the time of day)
    const bool walls = VrTownRebuild();
    // TRIAEVUM_VR_TEST_NO_SKY=1 (the backdrops' pictures: their sky left out): every scene without
    // its sky, the sun and the moon - the background's clear colour where they were
    static const bool noSky = std::getenv("TRIAEVUM_VR_TEST_NO_SKY") != nullptr;
    if (noSky) {
        if (pc == kSceneCommandSkyboxSettings) (void)memory.Write8(command + 4U, 0U);
        else for (uint32_t i = 4U; i <= 6U; ++i) (void)memory.Write8(command + i, 1U);
        std::fprintf(stderr, "TRIAEVUM_VR town: scene %d's sky left out (test)\n", scene);
        return;
    }
    // ... and the castle courtyard (69 by day, 70 by night: the child's stealth section), the same: black
    // above its walls in first person
    if (pc == kSceneCommandSkyboxSettings && walls && (scene == 27 || scene == 28 || scene == 69 || scene == 70) && bytes[4] == 0U &&
        Fast::Vr::Active() && Fast::Vr::CurrentSettings().View == Fast::Vr::ViewMode::FirstPerson) {
        (void)memory.Write8(command + 4U, 1U);
        std::fprintf(stderr, "TRIAEVUM_VR town: scene %d given the sky (skybox 1)\n", scene);
    }
    // The castle courtyard also turns its sky off - its disables command 01 01: the sky on again; its sun and moon
    // left off, as the scene has them
    if (pc != kSceneCommandSkyboxSettings && walls && (scene == 69 || scene == 70) && bytes[4] != 0U &&
        Fast::Vr::Active() && Fast::Vr::CurrentSettings().View == Fast::Vr::ViewMode::FirstPerson) {
        (void)memory.Write8(command + 4U, 0U);
        std::fprintf(stderr, "TRIAEVUM_VR town: scene %d's sky switched on\n", scene);
    }
}

// ---- The Market and the Temple of Time's courtyard as one area (oot3d_vr_town.h) ----------------------
namespace {

// The game's fields (the decomp's names; the 3DS SaveContext is the N64's with +0x188 from gameMode on)
constexpr uint32_t kSave = 0x00587958U;
constexpr uint32_t kSaveLinkAge = kSave + 0x04U;            // s32: 0 adult, 1 child
constexpr uint32_t kSaveGameModeField = kSave + 0x14E4U;    // s32, 0 = gameplay
constexpr uint32_t kSaveRespawnFlag = kSave + 0x14ECU;      // s32: 1 void-out, 2 grotto return, 3 Farore's
constexpr uint32_t kSaveRespawnReturn = kSave + 0x150CU;    // RespawnData[1], 0x1C: pos, yaw +0xC, params +0xE,
                                                            // entrance +0x10, room +0x12, data +0x13, flags +0x14/+0x18
constexpr uint32_t kSaveNextTransitionType = kSave + 0x15ABU;   // u8, 0xFF: the entrance's own (Play_Init)
constexpr uint32_t kPlaySceneNumberField = 0x104U;          // s16
constexpr uint32_t kPlayTransitionTrigger = 0x5C2DU;        // s8, 20 = start
constexpr uint32_t kPlayNextEntrance = 0x5C32U;             // s16
constexpr uint32_t kPlayerPointer = 0x20ACU;                // play: Link (Gameplay_SetupRespawnPoint's GET_PLAYER)

// The courtyard (the Temple of Time's front, scenes 35 by day, 36 by night, 37 ruined) in the Market's frame:
// drawn moved (520.1, 0, -130.5) (TownLinks), its collision in whole units
constexpr int16_t kCourtyardMoveX = 520, kCourtyardMoveZ = -130;
constexpr uint16_t kEntranceTempleDoor = 0x0053U;       // the courtyard's door: into the Temple of Time
constexpr uint16_t kEntranceFromTemple = 0x0472U;       // the Temple of Time out into the courtyard (its spawn 1)
constexpr uint16_t kEntranceMarketCarrier = 0x025EU;    // a Market entrance (its layers 32, 33, 34) to arrive by

std::filesystem::path gTownRomFsImage;
uint64_t gTownRomFsOffset = 0U;

constexpr uint32_t kTownCollisionBase = 0x06400000U;   // Free: the light overflow 0x06100000, object bank 0x06200000
constexpr uint32_t kTownCollisionSize = 0x20000U;
constexpr uint32_t kTownExitList = kTownCollisionBase + 0x1F000U;   // The Market's exits and the Temple's door
constexpr int kGossipStoneObject = 0x188;   // En_Gs 0x1B9's, the courtyard's own list
bool gTownCollisionMapped = false;
int gMergedScene = -1;       // the Market scene the courtyard was merged into as it loaded (-1: none)
uint32_t gDoorExit = 0U;     // the Temple door's exit index in that Market

// Shuffled ways may part the courtyard from the Market.
bool gTownApart = false;

bool TownSeamlessOn() {
    static const bool off = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TOWN_SEAMLESS");
        return value != nullptr && std::string(value) == "0";
    }();
    return !off && !gTownApart && VrTownRebuild() && Fast::Vr::Requested() &&
           Fast::Vr::CurrentSettings().View == Fast::Vr::ViewMode::FirstPerson;
}

uint32_t LoadU32(const std::vector<uint8_t> &b, size_t at) {
    return at + 4U <= b.size() ? static_cast<uint32_t>(b[at] | (b[at + 1] << 8) | (b[at + 2] << 16) | (static_cast<uint32_t>(b[at + 3]) << 24))
                               : 0U;
}
uint16_t LoadU16(const std::vector<uint8_t> &b, size_t at) {
    return at + 2U <= b.size() ? static_cast<uint16_t>(b[at] | (b[at + 1] << 8)) : 0U;
}

// A file of the game's RomFS (its level 3 at the image's offset: directory and file metadata, names in UTF-16)
// by its directory under the root and its name - read once
std::vector<uint8_t> TownRomFsFile(const std::string &directory, const std::string &name) {
    static std::map<std::string, std::vector<uint8_t>> cache;
    const std::string key = directory + "/" + name;
    if (const auto found = cache.find(key); found != cache.end()) return found->second;
    std::vector<uint8_t> out;
    std::ifstream image(gTownRomFsImage, std::ios::binary);
    const auto readAt = [&](uint64_t at, size_t size) {
        std::vector<uint8_t> bytes(size);
        image.clear();
        image.seekg(static_cast<std::streamoff>(gTownRomFsOffset + at));
        if (!image.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size))) bytes.clear();
        return bytes;
    };
    const std::vector<uint8_t> header = image ? readAt(0U, 0x28U) : std::vector<uint8_t>{};
    if (header.size() == 0x28U) {
        const std::vector<uint8_t> dirs = readAt(LoadU32(header, 0x0C), LoadU32(header, 0x10));
        const std::vector<uint8_t> files = readAt(LoadU32(header, 0x1C), LoadU32(header, 0x20));
        const uint64_t data = LoadU32(header, 0x24);
        const auto named = [](const std::vector<uint8_t> &meta, size_t at, size_t nameAt, const std::string &want) {
            const uint32_t length = LoadU32(meta, at);
            if (length != want.size() * 2U || nameAt + length > meta.size()) return false;
            for (size_t i = 0; i < want.size(); ++i)
                if (meta[nameAt + i * 2U] != static_cast<uint8_t>(want[i]) || meta[nameAt + i * 2U + 1U] != 0U) return false;
            return true;
        };
        // The root's children: parent, sibling, child, first file, next in hash, name length, name
        for (uint32_t dir = LoadU32(dirs, 0x08); dir != 0xFFFFFFFFU && dir + 0x18U <= dirs.size(); dir = LoadU32(dirs, dir + 0x04)) {
            if (!named(dirs, dir + 0x14, dir + 0x18, directory)) continue;
            // Its files: parent, sibling, data offset u64, size u64, next in hash, name length, name
            for (uint32_t file = LoadU32(dirs, dir + 0x0C); file != 0xFFFFFFFFU && file + 0x20U <= files.size();
                 file = LoadU32(files, file + 0x04)) {
                if (!named(files, file + 0x1C, file + 0x20, name)) continue;
                const uint64_t offset = LoadU32(files, file + 0x08) | (static_cast<uint64_t>(LoadU32(files, file + 0x0C)) << 32U);
                const uint64_t size = LoadU32(files, file + 0x10);
                if (size > 0U && size < (16U << 20U)) out = readAt(data + offset, static_cast<size_t>(size));
                break;
            }
            break;
        }
    }
    cache[key] = out;
    return out;
}

struct CollisionPoly {   // The 3DS's 0x14 bytes: type, vertex a and b with flags in their top 3 bits, c, a
    uint16_t Type = 0U, A = 0U, B = 0U, C = 0U, Marker = 0U;   // marker, the normal x 0x7FFF, the plane's distance
    int16_t Normal[3] = {};
    float Dist = 0.0F;
    uint32_t Index(int k) const { return k == 0 ? (A & 0x1FFFU) : k == 1 ? (B & 0x1FFFU) : static_cast<uint32_t>(C); }
};

struct Collision {
    std::array<int16_t, 6> Bounds{};   // min x y z, max x y z
    std::vector<std::array<int16_t, 3>> Vertices;
    std::vector<CollisionPoly> Polys;
    std::vector<std::array<uint32_t, 2>> Surfaces;   // data1: camera index bits 0-7, exit index 8-12
};

// A collision header's arrays: through `read` (guest memory, or a file's bytes), the header at `header`, its
// pointers from `base`
template <typename Read16, typename Read32>
bool LoadCollision(uint32_t header, uint32_t base, Read16 &&read16, Read32 &&read32, Collision *out) {
    uint16_t value = 0U;
    for (int i = 0; i < 6; ++i) {
        if (!read16(header + static_cast<uint32_t>(i) * 2U, &value)) return false;
        out->Bounds[static_cast<size_t>(i)] = static_cast<int16_t>(value);
    }
    uint16_t vertexCount = 0U, polyCount = 0U, surfaceCount = 0U;
    uint32_t vertices = 0U, polygons = 0U, surfaces = 0U;
    if (!read16(header + 0x0CU, &vertexCount) || !read16(header + 0x0EU, &polyCount) || !read16(header + 0x10U, &surfaceCount) ||
        !read32(header + 0x18U, &vertices) || !read32(header + 0x1CU, &polygons) || !read32(header + 0x20U, &surfaces))
        return false;
    vertices += base, polygons += base, surfaces += base;
    out->Vertices.assign(vertexCount, {});
    for (uint32_t i = 0U; i < vertexCount; ++i)
        for (uint32_t k = 0U; k < 3U; ++k) {
            if (!read16(vertices + i * 6U + k * 2U, &value)) return false;
            out->Vertices[i][k] = static_cast<int16_t>(value);
        }
    out->Polys.assign(polyCount, {});
    for (uint32_t i = 0U; i < polyCount; ++i) {
        const uint32_t at = polygons + i * 0x14U;
        auto &p = out->Polys[i];
        uint16_t normal[3] = {};
        uint32_t dist = 0U;
        if (!read16(at, &p.Type) || !read16(at + 2U, &p.A) || !read16(at + 4U, &p.B) || !read16(at + 6U, &p.C) ||
            !read16(at + 8U, &p.Marker) || !read16(at + 10U, &normal[0]) || !read16(at + 12U, &normal[1]) ||
            !read16(at + 14U, &normal[2]) || !read32(at + 16U, &dist))
            return false;
        for (int k = 0; k < 3; ++k) p.Normal[k] = static_cast<int16_t>(normal[k]);
        p.Dist = std::bit_cast<float>(dist);
    }
    out->Surfaces.assign(surfaceCount, {});
    for (uint32_t i = 0U; i < surfaceCount; ++i)
        if (!read32(surfaces + i * 8U, &out->Surfaces[i][0]) || !read32(surfaces + i * 8U + 4U, &out->Surfaces[i][1])) return false;
    return true;
}

// The courtyard's collision for this Market (32 -> shrine, 33 -> shrine_n, 34 -> shrine_r), from the RomFS:
// its scene file's command 0x03 (commands from 0x18, 8 bytes each, to 0x14; pointers from the resource base
// at +0x10, as the game's own handler takes them)
const Collision *CourtyardCollision(int marketScene) {
    static std::map<int, std::optional<Collision>> cache;
    if (const auto found = cache.find(marketScene); found != cache.end()) return found->second ? &*found->second : nullptr;
    auto &slot = cache[marketScene];
    const char *name = marketScene == 32 ? "shrine_info.zsi" : marketScene == 33 ? "shrine_n_info.zsi" : "shrine_r_info.zsi";
    const std::vector<uint8_t> file = TownRomFsFile("scene", name);
    for (size_t at = 0x18U; at + 8U <= file.size() && file.size() > 0x30U; at += 8U) {
        const uint32_t word = LoadU32(file, at);
        if ((word & 0xFFU) == 0x14U) break;
        if ((word & 0xFFU) != 0x03U) continue;
        Collision collision;
        const auto r16 = [&](uint32_t a, uint16_t *v) { return a + 2U <= file.size() && ((*v = LoadU16(file, a)), true); };
        const auto r32 = [&](uint32_t a, uint32_t *v) { return a + 4U <= file.size() && ((*v = LoadU32(file, a)), true); };
        if (LoadCollision(0x10U + LoadU32(file, at + 4U), 0x10U, r16, r32, &collision)) slot = std::move(collision);
        break;
    }
    std::fprintf(stderr, "TRIAEVUM_VR town courtyard: %s %s\n", name,
                 slot ? ("read from the RomFS: " + std::to_string(slot->Polys.size()) + " polygons").c_str()
                      : "not read (the courtyard stays its own area)");
    return slot ? &*slot : nullptr;
}

bool IsMarket(int scene) { return scene == 32 || scene == 33 || scene == 34; }

} // namespace

void SetVrTownRomFs(const std::filesystem::path &image, uint64_t level3Offset) {
    gTownRomFsImage = image;
    gTownRomFsOffset = level3Offset;
}

void PrepareVrTownCollision(Oot3dNativeGame::NativeA32Process &process) {
    if (gTownCollisionMapped || !TownSeamlessOn()) return;
    static bool tried = false;
    if (tried) return;
    tried = true;
    std::string error;
    // On the memory itself, as the actor light overflow's region: the process refuses new regions once its
    // thread runs
    if (process.Memory().IsMapped(kTownCollisionBase, 1U) ||
        !process.Memory().MapRegion({"vr_town_collision", kTownCollisionBase, kTownCollisionSize, true, false, {}}, &error)) {
        std::fprintf(stderr, "TRIAEVUM_VR town courtyard: no guest region at 0x%08X (%s) - the courtyard stays its own area\n",
                     kTownCollisionBase, error.c_str());
        return;
    }
    gTownCollisionMapped = true;
}

void ApplyVrTownCollision(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    if ((pc != kSceneCommandCollision && pc != kSceneCommandExitList) || !gTownCollisionMapped || !TownSeamlessOn()) return;
    const uint32_t base = state.r[0], play = state.r[1], command = state.r[2];
    uint16_t sceneBits = 0xFFFFU;
    uint32_t headerOffset = 0U;
    if (!memory.Read16(play + kPlaySceneNumberField, &sceneBits) || !memory.Read32(command + 4U, &headerOffset)) return;
    const int scene = static_cast<int16_t>(sceneBits);
    // The exit list (command 0x13, after the collision's 0x03): the Market's own, then the Temple's door
    if (pc == kSceneCommandExitList) {
        if (scene != gMergedScene || gDoorExit < 2U) return;
        bool ok = true;
        for (uint32_t i = 0U; i + 1U < gDoorExit; ++i) {
            uint16_t entrance = 0U;
            ok = ok && memory.Read16(base + headerOffset + i * 2U, &entrance) && memory.Write16(kTownExitList + i * 2U, entrance);
        }
        ok = ok && memory.Write16(kTownExitList + (gDoorExit - 1U) * 2U, kEntranceTempleDoor) &&
             memory.Write32(command + 4U, kTownExitList - base);
        std::fprintf(stderr, "TRIAEVUM_VR town courtyard: the Temple of Time's door is the Market's exit %u%s\n", gDoorExit,
                     ok ? "" : " - A WRITE FAILED");
        return;
    }
    gMergedScene = -1;
    if (!IsMarket(scene)) return;
    const Collision *courtyard = CourtyardCollision(scene);
    if (courtyard == nullptr) return;
    Collision market;
    const uint32_t header = base + headerOffset;
    if (!LoadCollision(header, base, [&](uint32_t a, uint16_t *v) { return memory.Read16(a, v); },
                       [&](uint32_t a, uint32_t *v) { return memory.Read32(a, v); }, &market))
        return;
    const auto exitOf = [](const Collision &c, uint16_t type) { return type < c.Surfaces.size() ? (c.Surfaces[type][0] >> 8U) & 0x1FU : 0U; };
    const auto bounds = [](const Collision &c, const CollisionPoly &p, int axis, bool max) {
        int16_t value = max ? -32768 : 32767;
        for (int k = 0; k < 3; ++k) {
            const int16_t v = c.Vertices[p.Index(k)][static_cast<size_t>(axis)];
            value = max ? std::max(value, v) : std::min(value, v);
        }
        return value;
    };
    // The Market's own: its road's end wall at x 1000 left out (the courtyard's road goes on past it), its
    // exit pad to the Temple's front (x 520..1000) kept as a floor with no exit; the Temple door's exit the
    // next after its own; the courtyard seen by the Market's main camera (its big floor's)
    uint32_t maxExit = 0U, camera = 0U;
    for (uint16_t t = 0U; t < market.Surfaces.size(); ++t) maxExit = std::max(maxExit, exitOf(market, t));
    std::vector<CollisionPoly> polys;
    int dropped = 0, cleared = 0;
    for (const auto &p : market.Polys) {
        if (p.Index(0) >= market.Vertices.size() || p.Index(1) >= market.Vertices.size() || p.Index(2) >= market.Vertices.size()) {
            polys.push_back(p);
            continue;
        }
        const int16_t minX = bounds(market, p, 0, false), maxX = bounds(market, p, 0, true);
        const int16_t minZ = bounds(market, p, 2, false), maxZ = bounds(market, p, 2, true);
        const bool floor = p.Normal[1] > 29000, wall = std::abs(p.Normal[1]) < 3000;
        if (wall && p.Normal[0] < -29000 && minX == 1000 && maxX == 1000 && minZ == -600 && maxZ == -420) {
            ++dropped;
            continue;
        }
        CollisionPoly kept = p;
        if (floor && exitOf(market, p.Type) != 0U && minX == 520 && maxX == 1000 && minZ == -600 && maxZ == -280) {
            auto surface = market.Surfaces[p.Type];
            surface[0] &= ~(0x1FU << 8U);
            market.Surfaces.push_back(surface);
            kept.Type = static_cast<uint16_t>(market.Surfaces.size() - 1U);
            ++cleared;
        }
        if (floor && exitOf(market, p.Type) == 0U && minX == -1000 && maxX == 1000 && minZ == -1000 && maxZ == 1000)
            camera = market.Surfaces[p.Type][0] & 0xFFU;
        polys.push_back(kept);
    }
    uint32_t doorExit = maxExit + 1U;
    // The courtyard's: moved into the Market's frame, its corners, polygons and surfaces after the Market's;
    // its exit to the Market (1) none, its door (2) the Market's new one
    const uint32_t vertexOffset = static_cast<uint32_t>(market.Vertices.size());
    const uint32_t surfaceOffset = static_cast<uint32_t>(market.Surfaces.size());
    std::vector<std::array<int16_t, 3>> vertices = market.Vertices;
    for (const auto &v : courtyard->Vertices)
        vertices.push_back({static_cast<int16_t>(v[0] + kCourtyardMoveX), v[1], static_cast<int16_t>(v[2] + kCourtyardMoveZ)});
    std::vector<std::array<uint32_t, 2>> surfaces = market.Surfaces;
    auto marketPolys = static_cast<uint32_t>(polys.size());
    for (const auto &s : courtyard->Surfaces) {
        const uint32_t exit = (s[0] >> 8U) & 0x1FU;
        const uint32_t mapped = exit == 2U ? doorExit : 0U;
        surfaces.push_back({(s[0] & ~0x1FFFU) | (mapped << 8U) | camera, s[1]});
    }
    for (CollisionPoly p : courtyard->Polys) {
        p.A = static_cast<uint16_t>((p.A & 0xE000U) | ((p.A & 0x1FFFU) + vertexOffset));
        p.B = static_cast<uint16_t>((p.B & 0xE000U) | ((p.B & 0x1FFFU) + vertexOffset));
        p.C = static_cast<uint16_t>(p.C + vertexOffset);
        p.Type = static_cast<uint16_t>(p.Type + surfaceOffset);
        // The plane moved with it: its distance less the normal's share of the move
        p.Dist -= (p.Normal[0] * static_cast<float>(kCourtyardMoveX) + p.Normal[2] * static_cast<float>(kCourtyardMoveZ)) / 32767.0F;
        polys.push_back(p);
    }
    std::array<int16_t, 6> box = market.Bounds;
    for (int axis = 0; axis < 3; ++axis) {
        const int16_t move = axis == 0 ? kCourtyardMoveX : axis == 2 ? kCourtyardMoveZ : 0;
        box[static_cast<size_t>(axis)] = std::min<int16_t>(box[static_cast<size_t>(axis)], static_cast<int16_t>(courtyard->Bounds[static_cast<size_t>(axis)] + move));
        box[static_cast<size_t>(axis) + 3U] =
            std::max<int16_t>(box[static_cast<size_t>(axis) + 3U], static_cast<int16_t>(courtyard->Bounds[static_cast<size_t>(axis) + 3U] + move));
    }
    // Edited in Blender (data/vr_town/override/scene_<n>_collision.twc, as the export's file): that collision whole in
    // place of the merged one - its corners, polygons, surface types, bounds and the door's exit number its own
    bool edited = false;
    if (TownOverrideOn()) {
        std::ifstream file(TownOverridePath(scene, "_collision.twc"), std::ios::binary);
        uint32_t magic = 0U, fileDoor = 0U, fileCamera = 0U, fileMarket = 0U, nv = 0U, np = 0U, ns = 0U;
        int32_t fileScene = -1;
        std::array<int16_t, 6> fileBox{};
        if (file && Get(file, &magic) && magic == 0x31435754U && Get(file, &fileScene) && fileScene == scene && Get(file, &fileDoor) &&
            Get(file, &fileCamera) && Get(file, &fileMarket) && Get(file, &fileBox) && Get(file, &nv) && Get(file, &np) && Get(file, &ns) &&
            nv > 0U && nv <= 0x1FFFU && np > 0U && np <= 8000U && ns > 0U && ns <= 256U) {
            std::vector<std::array<int16_t, 3>> v(nv);
            std::vector<CollisionPoly> p(np);
            std::vector<std::array<uint32_t, 2>> s(ns);
            bool good = true;
            for (auto &corner : v) good = good && Get(file, &corner);
            for (auto &poly : p) {
                good = good && Get(file, &poly.Type) && Get(file, &poly.A) && Get(file, &poly.B) && Get(file, &poly.C) && Get(file, &poly.Marker) &&
                       Get(file, &poly.Normal) && Get(file, &poly.Dist);
                good = good && poly.Type < ns && poly.Index(0) < nv && poly.Index(1) < nv && poly.Index(2) < nv;
            }
            for (auto &surface : s) good = good && Get(file, &surface);
            if (good) {
                vertices = std::move(v), polys = std::move(p), surfaces = std::move(s);
                box = fileBox, doorExit = fileDoor, camera = fileCamera, marketPolys = fileMarket;
                edited = true;
            } else {
                std::fprintf(stderr, "TRIAEVUM_VR town: %s is damaged - the merged collision used\n",
                             TownOverridePath(scene, "_collision.twc").c_str());
            }
        }
    }
    if (kMarketMoves && scene == 32 && edited && std::filesystem::exists(TownOverridePath(27, ".twn"))) {
        // Refit only the counter's four walls to the bench. All eight old
        // corners belong exclusively to those walls in the daytime export.
        constexpr std::array<int16_t, 3> counter[] = {
            {148,0,401}, {148,320,401}, {332,320,401}, {332,0,401},
            {148,0,460}, {148,320,460}, {332,0,460}, {332,320,460}
        };
        if (vertices.size() >= 48 && std::equal(std::begin(counter), std::end(counter), vertices.begin()+40)) {
            for (unsigned i = 40; i < 48; ++i) {
                auto &v = vertices[i];
                v[0] = v[0] == 148 ? 155 : 250;
                v[1] = v[1] == 0 ? 0 : 41;
                v[2] = v[2] == 401 ? 486 : 514;
            }
            for (auto &p : polys) {
                if (p.Index(0) < 40 || p.Index(0) >= 48) continue;
                const auto &v = vertices[p.Index(0)];
                p.Dist = -(p.Normal[0]*v[0] + p.Normal[2]*v[2]) / 32767.0F;
            }
        }
    }
    if (kMarketMoves && (scene == 32 || scene == 33) && edited) {
        // RepairMarket closes the fruit stall's open end with two crates: its solid box reaches out over them (from
        // z 272 to 298), where the file has it as it was.
        const auto end = [](const std::array<int16_t, 3> &v) { return (v[0] == -401 || v[0] == -460) && (v[1] == 0 || v[1] == 120) && v[2] == 272; };
        if (std::count_if(vertices.begin(), vertices.end(), end) == 4) {
            for (auto &p : polys)
                if (end(vertices[p.Index(0)]) && end(vertices[p.Index(1)]) && end(vertices[p.Index(2)])) p.Dist = -298.0F;
            for (auto &v : vertices)
                if (end(v)) v[2] = 298;
        }
    }
    if (vertices.size() > 0x1FFFU || doorExit > 31U) return;
    // The merged collision in the region: header (the Market's own, its counts, bounds and pointers changed:
    // offsets from the file's base, as the command expects - it adds the base itself), vertices, polygons,
    // surface types; the cameras and water boxes stay the Market's
    const uint32_t newHeader = kTownCollisionBase, newVertices = newHeader + 0x40U;
    const uint32_t newPolygons = newVertices + ((static_cast<uint32_t>(vertices.size()) * 6U + 15U) & ~15U);
    const uint32_t newSurfaces = newPolygons + static_cast<uint32_t>(polys.size()) * 0x14U;
    if (newSurfaces + surfaces.size() * 8U > kTownExitList) return;
    bool ok = true;
    for (uint32_t i = 0U; i < 0x2CU; i += 4U) {
        uint32_t word = 0U;
        ok = ok && memory.Read32(header + i, &word) && memory.Write32(newHeader + i, word);
    }
    for (uint32_t i = 0U; i < vertices.size(); ++i)
        for (uint32_t k = 0U; k < 3U; ++k) ok = ok && memory.Write16(newVertices + i * 6U + k * 2U, static_cast<uint16_t>(vertices[i][k]));
    for (uint32_t i = 0U; i < polys.size(); ++i) {
        const auto &p = polys[i];
        const uint32_t at = newPolygons + i * 0x14U;
        ok = ok && memory.Write16(at, p.Type) && memory.Write16(at + 2U, p.A) && memory.Write16(at + 4U, p.B) &&
             memory.Write16(at + 6U, p.C) && memory.Write16(at + 8U, p.Marker) &&
             memory.Write16(at + 10U, static_cast<uint16_t>(p.Normal[0])) && memory.Write16(at + 12U, static_cast<uint16_t>(p.Normal[1])) &&
             memory.Write16(at + 14U, static_cast<uint16_t>(p.Normal[2])) && memory.Write32(at + 16U, std::bit_cast<uint32_t>(p.Dist));
    }
    for (uint32_t i = 0U; i < surfaces.size(); ++i)
        ok = ok && memory.Write32(newSurfaces + i * 8U, surfaces[i][0]) && memory.Write32(newSurfaces + i * 8U + 4U, surfaces[i][1]);
    for (uint32_t i = 0U; i < 6U; ++i) ok = ok && memory.Write16(newHeader + i * 2U, static_cast<uint16_t>(box[i]));
    ok = ok && memory.Write16(newHeader + 0x0CU, static_cast<uint16_t>(vertices.size())) &&
         memory.Write16(newHeader + 0x0EU, static_cast<uint16_t>(polys.size())) &&
         memory.Write16(newHeader + 0x10U, static_cast<uint16_t>(surfaces.size())) &&
         memory.Write32(newHeader + 0x18U, newVertices - base) && memory.Write32(newHeader + 0x1CU, newPolygons - base) &&
         memory.Write32(newHeader + 0x20U, newSurfaces - base) && memory.Write32(command + 4U, newHeader - base);
    if (ok) gMergedScene = scene, gDoorExit = doorExit;
    // Its floors, for what can be seen from where (ZoneTable): the polygons facing mostly up
    if (ok) {
        std::vector<float> floors;
        for (const auto &p : polys) {
            if (p.Normal[1] < 0x5800) continue;   // ~0.69 of 0x7FFF: about 46 degrees from flat at most
            bool inRange = true;
            for (int k = 0; k < 3; ++k) inRange = inRange && p.Index(k) < vertices.size();
            if (!inRange) continue;
            for (int k = 0; k < 3; ++k)
                for (int a = 0; a < 3; ++a) floors.push_back(static_cast<float>(vertices[p.Index(k)][static_cast<size_t>(a)]));
        }
        std::lock_guard<std::mutex> lock(gTownFloorsLock);
        gTownFloors[scene] = std::move(floors);
    }
    // TRIAEVUM_VR_TOWN_EXPORT=1: the merged collision too, to data/vr_town/export/scene_<n>_collision.twc (for the
    // Blender model: the Market's polygons first, then the courtyard's, moved)
    if (std::getenv("TRIAEVUM_VR_TOWN_EXPORT") != nullptr) {
        std::error_code ignored;
        const std::string directory = Fast::Vr::DataDirectory() + "/vr_town/export";
        std::filesystem::create_directories(directory, ignored);
        std::ofstream file(directory + "/scene_" + std::to_string(scene) + "_collision.twc", std::ios::binary | std::ios::trunc);
        Put(file, 0x31435754U);   // "TWC1"
        Put(file, static_cast<int32_t>(scene)), Put(file, doorExit), Put(file, camera), Put(file, marketPolys);
        Put(file, box);
        Put(file, static_cast<uint32_t>(vertices.size())), Put(file, static_cast<uint32_t>(polys.size())),
            Put(file, static_cast<uint32_t>(surfaces.size()));
        for (const auto &v : vertices) Put(file, v);
        for (const auto &p : polys)
            Put(file, p.Type), Put(file, p.A), Put(file, p.B), Put(file, p.C), Put(file, p.Marker), Put(file, p.Normal), Put(file, p.Dist);
        for (const auto &s : surfaces) Put(file, s);
        std::fprintf(stderr, "TRIAEVUM_VR town export: scene %d's merged collision written%s\n", scene, file ? "" : " - FAILED");
    }
    if (edited)
        std::fprintf(stderr, "TRIAEVUM_VR town courtyard: scene %d's collision as edited in Blender: %zu vertices, %zu polygons, %zu surface "
                             "types, the Temple door exit %u, bounds x %d..%d z %d..%d%s\n",
                     scene, vertices.size(), polys.size(), surfaces.size(), doorExit, box[0], box[3], box[2], box[5],
                     ok ? "" : " - A WRITE FAILED");
    else
    std::fprintf(stderr, "TRIAEVUM_VR town courtyard: scene %d with the Temple of Time's courtyard (%zu of the courtyard's polygons; the "
                         "road's end wall %s, its exit pad %s): %zu vertices, %zu polygons, %zu surface types, bounds x %d..%d z %d..%d%s\n",
                 scene, courtyard->Polys.size(), dropped == 2 ? "out" : "NOT FOUND", cleared == 2 ? "a floor" : "NOT FOUND",
                 vertices.size(), polys.size(), surfaces.size(), box[0], box[3], box[2], box[5], ok ? "" : " - A WRITE FAILED");
}

// The game's grotto-return row set for an arrival at the courtyard's door, in the Market (its carrier entrance)
bool WriteCourtyardArrival(oot3d::recomp::a32::MemoryBus &memory, const float at[3], uint16_t yaw = 0xC000U) {
    bool ok = true;
    for (int i = 0; i < 3; ++i) ok = ok && memory.Write32(kSaveRespawnReturn + 4U * static_cast<uint32_t>(i), std::bit_cast<uint32_t>(at[i]));
    return ok && memory.Write16(kSaveRespawnReturn + 0x0CU, yaw) && memory.Write16(kSaveRespawnReturn + 0x0EU, 0x0F00U) &&
           memory.Write16(kSaveRespawnReturn + 0x10U, kEntranceMarketCarrier) && memory.Write8(kSaveRespawnReturn + 0x12U, 0U) &&
           memory.Write8(kSaveRespawnReturn + 0x13U, 0U) && memory.Write32(kSaveRespawnReturn + 0x14U, 0U) &&
           memory.Write32(kSaveRespawnReturn + 0x18U, 0U) && memory.Write32(kSaveRespawnFlag, 2U) &&
           memory.Write8(kSaveNextTransitionType, 4U);
}

void ApplyVrTownExit(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    if (pc != kPlayerExitTransitionSet || !gTownCollisionMapped || !TownSeamlessOn()) return;
    const uint32_t play = state.r[10];
    uint16_t nextBits = 0xFFFFU;
    uint8_t trigger = 0U;
    uint32_t respawnFlag = 1U, age = 1U;
    if (!memory.Read8(play + kPlayTransitionTrigger, &trigger) || !memory.Read16(play + kPlayNextEntrance, &nextBits) ||
        !memory.Read32(kSaveRespawnFlag, &respawnFlag) || !memory.Read32(kSaveLinkAge, &age))
        return;
    // Out of the Temple of Time into its courtyard: into the Market instead, set down where the courtyard's own
    // arrival is (its spawn 1, moved: at the Temple's door, facing away from it, walking out) - the game's
    // grotto-return row; the fade the game chose (and its way in: the arrival's own, 4)
    if (trigger != 20U || nextBits != kEntranceFromTemple || respawnFlag != 0U) return;
    if constexpr (Randomizer::Enabled)
        if (Randomizer::Travels.Moved(memory, kEntranceFromTemple)) return;   // EnterVrTownCourtyard, if it is where he ends up
    const int market = age != 0U ? 32 : 34;   // The courtyard's collision must be there to stand on: by day as a child, or ruined
    if (CourtyardCollision(market) == nullptr) return;
    const float at[3] = {1346.0F + kCourtyardMoveX, 110.0F, -1180.0F + kCourtyardMoveZ};
    const bool ok = WriteCourtyardArrival(memory, at) && memory.Write16(play + kPlayNextEntrance, kEntranceMarketCarrier);
    std::fprintf(stderr, "TRIAEVUM_VR town courtyard: out of the Temple of Time into the Market's courtyard at %.0f %.0f %.0f%s\n",
                 at[0], at[1], at[2], ok ? "" : " - A WRITE FAILED");
}

void SetVrTownApart(bool apart) { gTownApart = apart; }

void EnterVrTownCourtyard(uint32_t play, oot3d::recomp::a32::MemoryBus &memory) {
    uint32_t age = 1U;
    if (!gTownCollisionMapped || !TownSeamlessOn() || !memory.Read32(kSaveLinkAge, &age) ||
        CourtyardCollision(age != 0U ? 32 : 34) == nullptr) return;
    const float at[3] = {1346.0F + kCourtyardMoveX, 110.0F, -1180.0F + kCourtyardMoveZ};
    (void)(WriteCourtyardArrival(memory, at) && memory.Write16(play + kPlayNextEntrance, kEntranceMarketCarrier));
}

uint16_t VrTownTestWarpEntrance(uint16_t entrance, oot3d::recomp::a32::MemoryBus &memory) {
    if (entrance != kEntranceFromTemple || !TownSeamlessOn()) return entrance;
    // Tests: a warp out of the Temple of Time arrives as the door does (ApplyVrTownExit) - in the Market, at the
    // courtyard's arrival (else it would be the courtyard's own area)
    // TRIAEVUM_VR_TEST_COURT_AT="<x>,<y>,<z>,<yaw degrees>": set down there instead (anywhere in the joined Market: the
    // arrival places Link where TRIAEVUM_VR_TEST_PLACE's move would be pulled back)
    float at[3] = {1346.0F + kCourtyardMoveX, 110.0F, -1180.0F + kCourtyardMoveZ}, degrees = 270.0F;
    if (const char *text = std::getenv("TRIAEVUM_VR_TEST_COURT_AT"))
        (void)std::sscanf(text, "%f,%f,%f,%f", &at[0], &at[1], &at[2], &degrees);
    const auto yaw = static_cast<uint16_t>(std::lround(degrees / 360.0F * 65536.0F) & 0xFFFF);
    return WriteCourtyardArrival(memory, at, yaw) ? kEntranceMarketCarrier : entrance;
}

uint8_t VrTownCourtWallEye(oot3d::recomp::a32::MemoryBus &memory, float low[3], float high[3]) {
    uint32_t play = 0U, player = 0U, bits[3] = {};
    if (gMergedScene < 0 || VrCurrentScene(memory) != gMergedScene || !memory.Read32(0x005043E0U, &play) || play == 0U ||
        !memory.Read32(play + kPlayerPointer, &player) || player == 0U)
        return 0U;
    const uint8_t walls = CourtWallChecked(gMergedScene);
    if (walls == 0U) return 0U;
    for (uint32_t i = 0; i < 3U; ++i)
        if (!memory.Read32(player + 0x28U + i * 4U, &bits[i])) return 0U;
    const float at[3] = {std::bit_cast<float>(bits[0]), std::bit_cast<float>(bits[1]), std::bit_cast<float>(bits[2])};
    if (!std::isfinite(at[0]) || !std::isfinite(at[1]) || !std::isfinite(at[2])) return 0U;
    // The eyes within 120 of Link across - the head leaning, a step in the room, and a second's walk ahead: an actor let
    // in again fades in over a few frames, so it is let in before the eye can see it - and 20 above his feet to 30 over
    // his eye (a child's about 75 up, an adult's about 110)
    uint32_t age = 1U;
    (void)memory.Read32(kSaveLinkAge, &age);
    low[0] = at[0] - 120.0F, low[1] = at[1] + 20.0F, low[2] = at[2] - 120.0F;
    high[0] = at[0] + 120.0F, high[1] = at[1] + (age != 0U ? 105.0F : 140.0F), high[2] = at[2] + 120.0F;
    return walls;
}

// These single-room daytime scenes each own their actor list. Keep the original
// actor variants and the two stall crowds distinct. Night and ruins are untouched.
// They leave the square on the Quest only (kMarketMoves), to save draws there. The PC leaves them where the game
// puts them.
// The stall crowd is one animated model, and its seller stands in the middle of the wares. The seller's own bone is moved
// back by as much as clears them through the whole of the animation, in this scene's loaded copy, or put where it was.
static void PlaceSeller(oot3d::recomp::a32::MemoryBus &memory, uint32_t bank, unsigned count, bool back) {
    constexpr uint32_t kMagic = 0x0152415AU, kTrack = 0x16320U, kHermite = 2U, kKeys = 23U;   // "ZAR", its z over the time
    constexpr float kBack = 5500.0F, kForward = 3000.0F;   // (hundredths of a unit; as it is, never past kForward)
    for (unsigned i = 0U; i < count; ++i) {
        const uint32_t slot = bank + 4U + 0x80U * i;
        uint16_t id = 0U;
        uint32_t data = 0U, magic = 0U, kind = 0U, keys = 0U;
        if (!memory.Read16(slot, &id) || id != 0x182U) continue;
        if (!memory.Read32(slot + 4U, &data) || data == 0U || !memory.Read32(data, &magic) || magic != kMagic ||
            !memory.Read32(data + kTrack, &kind) || kind != kHermite || !memory.Read32(data + kTrack + 4U, &keys) || keys != kKeys)
            return;
        for (uint32_t key = 0U; key < kKeys; ++key) {
            const uint32_t at = data + kTrack + 0x14U + key * 0x10U;
            uint32_t bits = 0U;
            if (!memory.Read32(at, &bits)) return;
            const float value = std::bit_cast<float>(bits);
            if (!(value > 0.0F) || value > kForward + kBack || (value > kForward) == back) return;   // (there already)
            (void)memory.Write32(at, std::bit_cast<uint32_t>(back ? value + kBack : value - kBack));
        }
        static bool reported = false;
        if (!reported) std::fprintf(stderr, "TRIAEVUM_VR town: the stall's seller moved back behind the wares\n");
        reported = true;
        return;
    }
}

static void MarketResidents(Oot3dNativeGame::NativeA32Process &process) {
    struct Resident {
        uint16_t id, params, object;
        int destination;
        float x, z;
        int yaw;
    };
    static constexpr Resident residents[] = {
        {0x16E, 0x789, 0x111, 27, 115, 2400, -27307},
        {0x16E, 0x78A, 0x111, 27, 102, 2359, 6007},
        // En_Mu's animated group includes the jumping stall attendant.
        {0x1AD, 0x000, 0x182, 27, -158, 2400, -16384},
        {0x16E, 0x087, 0x10C, 30, -589, 821, 6007},
        {0x16E, 0x788, 0x108, 30, -562, 863, -27307},
    };
    auto &memory = process.Memory();
    static uint32_t lastPlayer = 0;
    static int lastScene = -1;
    static bool settled = false;
    const int scene = VrCurrentScene(memory);
    uint32_t play = 0, player = 0;
    if ((scene != 27 && scene != 30 && scene != 32) || !TownSeamlessOn() ||
        !memory.Read32(0x005043E0U, &play) || !play || !memory.Read32(play + kPlayerPointer, &player) || !player) {
        lastScene = -1;
        return;
    }
    if (scene != lastScene || player != lastPlayer) {
        lastScene = scene;
        lastPlayer = player;
        settled = false;
    }
    if (settled) return;
    uint8_t phase = 0, room = 0;
    if (!memory.Read8(play + 0x101U, &phase) || phase != 2 || !memory.Read8(play + 0x4C30U, &room) ||
        room != 0 || VrModelFactoryBusy(memory)) return;
    // Never remove other En_Hy variants or make a second copy after a reload.
    uint32_t actor = 0;
    if (!memory.Read32(play + 0x2098U + 4U * 8U + 4U, &actor)) return;
    uint32_t present[std::size(residents)]{};
    bool guard = false;
    for (unsigned i = 0; actor; ++i) {
        uint16_t id = 0, params = 0;
        if (i >= 256 || !memory.Read16(actor, &id) || !memory.Read16(actor + 0x1CU, &params)) return;
        for (size_t j = 0; j < std::size(residents); ++j)
            if (id == residents[j].id && params == residents[j].params) present[j] = actor;
        if (id == 0x178 && params == 0xFF08) guard = true;
        if (!memory.Read32(actor + 0x130U, &actor)) return;
    }
    std::string error;
    if (scene == 32) {
        if (!present[0] || !present[1]) return;
        for (size_t i = 0; i < std::size(residents); ++i) {
            if (!present[i]) continue;
            if (!process.InvokeFunction(0x00374428U, std::array<uint32_t, 1>{present[i]}, 0x60000000U, &error)) return;
        }
        settled = true;
        std::fprintf(stderr, "TRIAEVUM_VR town: residents left the square for the drawbridge and alley\n");
        return;
    }
    if (scene == 27 && !guard) return;
    const uint32_t bank = play + 0x3A58U;
    uint8_t count = 0;
    if (!memory.Read8(bank, &count) || count < (scene == 27 ? 5 : 14) || count > 19) return;
    // Use the native room's object loader. Wait for all required archives before
    // spawning anyone and append at most one request per update.
    for (const auto &resident : residents) {
        if (resident.destination != scene) continue;
        bool ready = false;
        for (unsigned i = 0; i < count; ++i) {
            uint16_t id = 0;
            if (!memory.Read16(bank + 4U + 0x80U * i, &id) || static_cast<int16_t>(id) <= 0) return;
            ready |= id == resident.object;
        }
        if (!ready) {
            const uint32_t slot = bank + 0x80U * count;
            if (count < 19 && memory.Write16(slot + 4U, static_cast<uint16_t>(-resident.object)) &&
                memory.Write32(slot + 8U, 0) && memory.Write32(slot + 0x10U, 0))
                (void)memory.Write8(bank, count + 1);
            return;
        }
    }
    // En_Hy 7 follows path 1 after dialogue. The alley has no path command,
    // so the native lookup would otherwise return address 8. Keep her on
    // the paving behind the pair, clear of the doorway.
    if (scene == 30) {
        constexpr uint32_t paths = kTownCollisionBase + kTownCollisionSize - 0x80U;
        constexpr uint32_t points = paths + 0x20U;
        uint32_t current = 0;
        if (!gTownCollisionMapped || !memory.Read32(play + 0x5C20U, &current)) return;
        if (!current) {
            constexpr int16_t route[] = {-589, 0, 801, -589, 0, 910};
            for (unsigned i = 0; i < std::size(route); ++i)
                if (!memory.Write16(points + i * 2, static_cast<uint16_t>(route[i]))) return;
            if (!memory.Write32(paths + 8, 2) || !memory.Write32(paths + 12, points) ||
                !memory.Write32(play + 0x5C20U, paths)) return;
        }
    }
    for (size_t i = 0; i < std::size(residents); ++i) {
        const auto &resident = residents[i];
        if (present[i] || resident.destination != scene) continue;
        if (resident.id == 0x1ADU) PlaceSeller(memory, bank, count, true);
        auto call = process.PrimaryThreadState();
        const uint32_t sp = (call.r[13] - 0x100U) & ~7U;
        call.r[13] = sp;
        call.r[0] = play + 0x208CU;
        call.r[1] = play;
        call.r[2] = resident.id;
        call.r[3] = 0U;
        call.vfp[0] = std::bit_cast<uint32_t>(resident.x);
        call.vfp[1] = 0U;
        call.vfp[2] = std::bit_cast<uint32_t>(resident.z);
        if (!memory.Write32(sp, static_cast<uint32_t>(resident.yaw)) || !memory.Write32(sp + 4U, 0) ||
            !memory.Write32(sp + 8U, resident.params) || !memory.Write32(sp + 12U, 1) ||
            !process.InvokeFunctionWithState(0x003738D0U, call, 0x60000000U, &error) || !call.r[0]) {
            settled = true;
            std::fprintf(stderr, "TRIAEVUM_VR town: resident %x:%x spawn failed %s\n", resident.id, resident.params, error.c_str());
        }
        return;
    }
    settled = true;
    std::fprintf(stderr, "TRIAEVUM_VR town: residents present in scene %d\n", scene);
}

void ApplyVrStallCrowd(oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    // Both crowds in the square share the one animation, and the red stall has a wall where its seller would go
    const uint32_t bank = state.r[1] + 0x3A58U;
    uint16_t params = 0U;
    uint8_t count = 0U;
    if (kMarketMoves || VrCurrentScene(memory) != 32 || !TownSeamlessOn() || !memory.Read16(state.r[0] + 0x1CU, &params) ||
        !memory.Read8(bank, &count) || count > 19U)
        return;
    PlaceSeller(memory, bank, count, params == 0U);
}

// Where the whole field is drawn past the drawbridge (kWholeField): the game's own trees and signpost out there, and by
// day the child's bridge its chains. Each where the field has it, and only those that can be seen from the gate.
static void FieldActors(Oot3dNativeGame::NativeA32Process &process) {
    struct Thing {
        int scene;
        uint16_t id, params, object;
        float x, y, z;   // in the field's world
        int yaw;
    };
    static constexpr uint16_t kTree = 0x77, kSign = 0x39, kBridge = 0x4A;
    static constexpr Thing things[] = {
        {27, kBridge, 0x0000, 0x02F, 158, 0, 1070, 0},   // (makes the other side's chain itself)
        {27, kTree, 0x0B00, 0x07C, -2000, 60, 5280, 0},
        {27, kTree, 0x0200, 0x07C, 3117, 280, 4238, 0},
        {27, kTree, 0x0B00, 0x07C, 3276, -2, 971, 0},
        {27, kTree, 0x0B87, 0x07C, -1448, 0, 620, 0},
        {27, kTree, 0x0205, 0x07C, -1244, 0, 819, 0},
        {27, kTree, 0x0205, 0x07C, -1041, 0, 1021, 0},
        {27, kSign, 0x3A0A, 0x000, -130, 0, 2105, -16384},
        {29, kTree, 0x0B00, 0x07C, -2000, 60, 5280, 0},
        {29, kTree, 0x0700, 0x07C, 3117, 280, 4238, 0},
        {29, kTree, 0x0B00, 0x07C, 3276, -2, 971, 0},
        {29, kTree, 0x0B0A, 0x07C, -1448, 0, 620, 0},
        {29, kTree, 0x0787, 0x07C, -1244, 0, 819, 0},
        {29, kTree, 0x0787, 0x07C, -1041, 0, 1021, 0},
        {29, kSign, 0x3A0A, 0x000, -130, 0, 2105, -16384},
    };
    if (!kWholeField) return;
    auto &memory = process.Memory();
    static uint32_t lastPlayer = 0U;
    static int lastScene = -1;
    static size_t next = 0U;
    const int scene = VrCurrentScene(memory);
    uint32_t play = 0U, player = 0U;
    if ((scene != 27 && scene != 29) || !TownSeamlessOn() || !memory.Read32(0x005043E0U, &play) || play == 0U ||
        !memory.Read32(play + kPlayerPointer, &player) || player == 0U) {
        lastScene = -1;
        return;
    }
    if (scene != lastScene || player != lastPlayer) lastScene = scene, lastPlayer = player, next = 0U;
    while (next < std::size(things) && things[next].scene != scene) ++next;
    if (next >= std::size(things)) return;
    uint8_t phase = 0U, room = 0U, count = 0U;
    const uint32_t bank = play + 0x3A58U;
    if (!memory.Read8(play + 0x101U, &phase) || phase != 2U || !memory.Read8(play + 0x4C30U, &room) || room != 0U ||
        VrModelFactoryBusy(memory) || !memory.Read8(bank, &count) || count == 0U || count > 19U)
        return;
    const Thing &thing = things[next];
    // Its object, asked for as a room's are; nothing before every object asked for is in
    bool ready = thing.object == 0U;
    for (unsigned i = 0U; i < count; ++i) {
        uint16_t id = 0U;
        if (!memory.Read16(bank + 4U + 0x80U * i, &id) || static_cast<int16_t>(id) <= 0) return;
        ready = ready || id == thing.object;
    }
    if (!ready) {
        const uint32_t slot = bank + 0x80U * count;
        if (count < 19U && memory.Write16(slot + 4U, static_cast<uint16_t>(-thing.object)) && memory.Write32(slot + 8U, 0U) &&
            memory.Write32(slot + 0x10U, 0U))
            (void)memory.Write8(bank, static_cast<uint8_t>(count + 1U));
        return;
    }
    // A tree stands on the ground under it or is taken away, and the street has none out there: made on the street,
    // then put in its place before it is ever drawn
    std::string error;
    auto call = process.PrimaryThreadState();
    const uint32_t sp = (call.r[13] - 0x100U) & ~7U;
    const bool tree = thing.id == kTree;
    const float there[3] = {thing.x, thing.y, thing.z + kFieldShiftZ};
    call.r[13] = sp;
    call.r[0] = play + 0x208CU, call.r[1] = play, call.r[2] = thing.id, call.r[3] = 0U;
    call.vfp[0] = std::bit_cast<uint32_t>(tree ? 0.0F : there[0]);
    call.vfp[1] = std::bit_cast<uint32_t>(tree ? 0.0F : there[1]);
    call.vfp[2] = std::bit_cast<uint32_t>(tree ? 2600.0F : there[2]);
    const bool made = memory.Write32(sp, static_cast<uint32_t>(thing.yaw)) && memory.Write32(sp + 4U, 0U) &&
                      memory.Write32(sp + 8U, thing.params) && memory.Write32(sp + 12U, 1U) &&
                      process.InvokeFunctionWithState(0x003738D0U, call, 0x60000000U, &error) && call.r[0] != 0U;
    if (made && tree) {
        const uint32_t actor = call.r[0];
        for (uint32_t a = 0U; a < 3U; ++a) {
            const uint32_t bits = std::bit_cast<uint32_t>(there[a]);
            (void)memory.Write32(actor + 0x08U + a * 4U, bits);
            (void)memory.Write32(actor + 0x28U + a * 4U, bits);
        }
        (void)memory.Write32(actor + 0xFCU, std::bit_cast<uint32_t>(9000.0F));   // (drawn from this far)
    }
    std::fprintf(stderr, "TRIAEVUM_VR town: field %X:%04X %s at %.0f %.0f %.0f in scene %d %s\n", thing.id, thing.params,
                 made ? "put" : "not made", there[0], there[1], there[2], scene, error.c_str());
    ++next;
}

// The courtyard's people: its four Gossip Stones (En_Gs 0x1B9, object 0x188 - loaded with the Market's room,
// above; the same four in all three of its scenes, its room's actor list), there only while Link is near the
// courtyard: Actor_Spawn (0x003738D0) within 1400 units of them, Actor_Kill (0x00374428) past 1700 - each
// only once its actor is checked to be still that stone (its id, where it was put)
void VrTownCourtyardActors(Oot3dNativeGame::NativeA32Process &process) {
    if (kMarketMoves) MarketResidents(process);
    FieldActors(process);
    auto &memory = process.Memory();
    if (uint16_t now = 0U; memory.Read16(kSave + 0x0CU, &now)) gTownDayTime.store(now, std::memory_order_relaxed);
    struct Stone {
        float Z;
        uint16_t Params;
    };
    constexpr std::array<Stone, 4> kStones{{{-680.0F, 0x3806U}, {-615.0F, 0x3907U}, {-550.0F, 0x3A0EU}, {-485.0F, 0x3B10U}}};
    constexpr float kStoneX = 1000.0F + kCourtyardMoveX, kStoneY = 60.0F;
    static std::array<uint32_t, 4> actors{};
    static uint32_t scenePlayer = 0U;
    static int wait = 0;
    uint32_t play = 0U, player = 0U, positionBits[3] = {};
    if (gMergedScene < 0 || VrCurrentScene(memory) != gMergedScene || !memory.Read32(0x005043E0U, &play) || play == 0U ||
        !memory.Read32(play + kPlayerPointer, &player) || player == 0U || !memory.Read32(player + 0x28U, &positionBits[0]) ||
        !memory.Read32(player + 0x30U, &positionBits[2])) {
        actors = {}, scenePlayer = 0U;   // Another scene: its actors went with the last one
        return;
    }
    // Tests: TRIAEVUM_VR_COURTYARD_STONES=0 - no Gossip Stones (to compare GPU time: the stones' object in
    // the bank extension's slot against none)
    if (static const bool noStones = [] {
            const char *value = std::getenv("TRIAEVUM_VR_COURTYARD_STONES");
            return value != nullptr && value[0] == '0';
        }();
        noStones)
        return;
    if (player != scenePlayer) actors = {}, scenePlayer = player, wait = 30;   // This scene's own Link: a new load
    if (wait > 0) {
        --wait;
        return;
    }
    const float x = std::bit_cast<float>(positionBits[0]), z = std::bit_cast<float>(positionBits[2]);
    const float distance = std::hypot(x - kStoneX, z - (-582.0F + kCourtyardMoveZ));
    const auto stillThere = [&](size_t i) {
        uint16_t id = 0U;
        uint32_t px = 0U, pz = 0U;
        return actors[i] != 0U && memory.Read16(actors[i], &id) && id == 0x1B9U && memory.Read32(actors[i] + 0x28U, &px) &&
               memory.Read32(actors[i] + 0x30U, &pz) && std::fabs(std::bit_cast<float>(px) - kStoneX) < 1.0F &&
               std::fabs(std::bit_cast<float>(pz) - (kStones[i].Z + kCourtyardMoveZ)) < 1.0F;
    };
    if (distance > 1700.0F) {
        int gone = 0;
        for (size_t i = 0; i < actors.size(); ++i) {
            if (stillThere(i)) {
                std::string error;
                const std::array<uint32_t, 1> args{actors[i]};
                gone += process.InvokeFunction(0x00374428U, args, 0x60000000U, &error) ? 1 : 0;
            }
            actors[i] = 0U;
        }
        if (gone > 0) std::fprintf(stderr, "TRIAEVUM_VR town courtyard: the Gossip Stones gone (Link %.0f units off)\n", distance);
        return;
    }
    if (distance > 1400.0F) return;
    // Their object: in the bank, or queued in its next native slot as the field's enemies'; with all 19 native
    // slots taken (the Market by day) asked of the object bank extension (an extra slot, loaded at the end of
    // the native bank's next update inside the game's frame) - the stones then spawn once it is there
    bool fullBank = false;
    {
        const uint32_t objects = play + 0x3A58U;
        uint8_t count = 0U;
        if (!memory.Read8(objects, &count) || count == 0U || count > 19U) return;
        bool loading = false, there = false;
        for (uint32_t i = 0; i < count; ++i) {
            uint16_t idBits = 0U;
            (void)memory.Read16(objects + i * 0x80U + 4U, &idBits);
            const int id = static_cast<int16_t>(idBits);
            loading = loading || id < 0;
            there = there || id == kGossipStoneObject;
        }
        if (loading) return;
        if (!there && count >= 19U) fullBank = true;
        if (!there && !fullBank) {
            const uint32_t entry = objects + count * 0x80U;
            (void)memory.Write16(entry + 4U, static_cast<uint16_t>(-kGossipStoneObject));
            (void)memory.Write32(entry + 0x10U, 0U);
            (void)memory.Write32(entry + 8U, 0U);
            (void)memory.Write8(objects, static_cast<uint8_t>(count + 1U));
            std::fprintf(stderr, "TRIAEVUM_VR town courtyard: the Gossip Stones' object queued as the Market's object %u\n",
                         static_cast<unsigned>(count));
            return;
        }
    }
    int made = 0, missing = 0;
    for (size_t i = 0; i < kStones.size(); ++i) {
        if (stillThere(i)) continue;
        ++missing;
        auto call = process.PrimaryThreadState();
        const uint32_t sp = (call.r[13] - 0x100U) & ~7U;
        call.r[13] = sp;
        call.r[0] = play + 0x208CU, call.r[1] = play, call.r[2] = 0x1B9U, call.r[3] = 0U;   // Rot x
        const float at[3] = {kStoneX, kStoneY, kStones[i].Z + kCourtyardMoveZ};
        for (int axis = 0; axis < 3; ++axis) call.vfp[axis] = std::bit_cast<uint32_t>(at[axis]);
        std::string error;
        const bool ok = memory.Write32(sp, 0xFFFFC000U) && memory.Write32(sp + 4U, 0U) && memory.Write32(sp + 8U, kStones[i].Params) &&
                        memory.Write32(sp + 0xCU, 1U) && process.InvokeFunctionWithState(0x003738D0U, call, 0x60000000U, &error);
        actors[i] = ok ? call.r[0] : 0U;
        made += actors[i] != 0U ? 1 : 0;
    }
    if (made == 0 && missing > 0 && fullBank) {
        // Not in an extra slot yet: asked for, tried again in a second
        Oot3dNativeGame::ObjectBankExtension::RequestLoad(static_cast<uint16_t>(kGossipStoneObject));
        static int asked = 0;
        if (asked++ < 3)
            std::fprintf(stderr, "TRIAEVUM_VR town courtyard: the native object bank is full - the Gossip Stones' object asked of "
                                 "the bank extension\n");
        wait = 30;
        return;
    }
    if (missing > 0)
        std::fprintf(stderr, "TRIAEVUM_VR town courtyard: %d of %d Gossip Stones spawned (Link %.0f units off)%s\n", made, missing, distance,
                     made < missing ? " - the rest again in a second (their object still loading?)" : "");
    if (made < missing) wait = 30;
}

// ---- The Market's music by the Temple courtyard (oot3d_vr_town.h) --------------------------------------
namespace {

constexpr uint32_t kSeqPlayers = 0x005AF450U;        // the sequence players (4 pointers; +0x9C the sequence id)
constexpr uint32_t kVolumeScales = 0x005AF460U;      // per player 0x50: scales of 0x10 {current, target, step, frames}
constexpr uint32_t kVolumeScalesDirty = 0x0054AB94U; // per player, a byte

// As Audio_SetVolumeScaleFade (0x00355FAC) does it: the target is (volume / 127) squared, reached in that
// many frames (0: at once)
void SetVolumeScale(oot3d::recomp::a32::MemoryBus &memory, uint32_t player, uint32_t scale, int volume, uint32_t frames) {
    const uint32_t entry = kVolumeScales + player * 0x50U + scale * 0x10U;
    const float level = static_cast<float>(std::clamp(volume, 0, 127)) / 127.0F, target = level * level;
    uint32_t currentBits = 0U;
    if (!memory.Read32(entry, &currentBits)) return;
    float current = std::bit_cast<float>(currentBits);
    if (frames == 0U) {
        frames = 1U;
        current = target;
        (void)memory.Write32(entry, std::bit_cast<uint32_t>(current));
    }
    (void)memory.Write32(entry + 4U, std::bit_cast<uint32_t>(target));
    (void)memory.Write32(entry + 8U, std::bit_cast<uint32_t>((target - current) / static_cast<float>(frames)));
    (void)memory.Write32(entry + 0xCU, frames);
    (void)memory.Write8(kVolumeScalesDirty + player, 1U);
}

uint64_t HashBytes(std::span<const uint8_t> bytes, uint64_t hash = 0xCBF29CE484222325ULL) {
    size_t i = 0U;
    for (; i + 8U <= bytes.size(); i += 8U) {
        uint64_t word = 0U;
        std::memcpy(&word, bytes.data() + i, 8U);
        hash = (hash ^ word) * 0x100000001B3ULL, hash ^= hash >> 31U;
    }
    for (; i < bytes.size(); ++i) hash = (hash ^ bytes[i]) * 0x100000001B3ULL;
    return hash;
}

struct SolidJob {
    uint64_t Name = 0U;   // by what it is made of
    std::atomic<bool> Done{false};
    Oot3dVrSolid::Model Made;
#if defined(__ANDROID__)
    uint64_t LastSceneUse = 0;  // Only the draw thread touches these fields.
    bool Superseded = false;
#endif
};
#if defined(__ANDROID__)
// Count the backing allocations retained by a completed job. Shared streams may
// also be in flight on the renderer, which owns its own references.
size_t SolidBytes(const Oot3dVrSolid::Model &m) {
    size_t n = sizeof(SolidJob) + m.Replaced.capacity() * sizeof(uint32_t) +
               m.Cells.capacity() * sizeof(Oot3dVrSolid::Cell) + m.Batches.capacity() * sizeof(Oot3dVrSolid::Batch);
    for (const auto &c : m.Cells) n += c.Far.capacity() * sizeof(uint32_t);
    for (const auto &b : m.Batches) {
        n += b.St.capacity() * sizeof(b.St.front());
        for (const auto *bytes : {&b.Positions, &b.Normals, &b.Colours, &b.Indices})
            if (*bytes) n += (*bytes)->capacity();
    }
    return n;
}
// Only on a scene change, after dropping the old draws. Keep recent models
// for return visits. Leave builders and every other live owner alone.
void TrimSolidJobs(std::unordered_map<uint64_t, std::shared_ptr<SolidJob>> &jobs, int scene) {
    if (jobs.empty()) return;
    constexpr size_t budget = 96ULL << 20;
    struct Entry { uint64_t Name, Age; size_t Bytes; bool Obsolete; };
    std::vector<Entry> idle;
    size_t total = 0U;
    for (const auto &[name, job] : jobs) {
        if (!job || !job->Done.load(std::memory_order_acquire)) continue;
        const size_t bytes = SolidBytes(job->Made);
        total += bytes;
        if (job.use_count() == 1) idle.push_back({name, job->LastSceneUse, bytes, job->Superseded});
    }
    std::sort(idle.begin(), idle.end(), [](const Entry &a, const Entry &b) {
        if (a.Obsolete != b.Obsolete) return a.Obsolete;
        return a.Age < b.Age;
    });
    size_t retained = total;
    std::vector<std::shared_ptr<SolidJob>> retired;
    for (const auto &entry : idle) {
        if (!entry.Obsolete && retained <= budget && jobs.size() <= 512U) break;
        auto it = jobs.find(entry.Name);
        retired.push_back(std::move(it->second));
        jobs.erase(it);
        retained -= entry.Bytes;
    }
    std::fprintf(stderr, "OQ_MEM1 scene=%d models=%zu kept_kib=%zu retired_kib=%zu\n",
                 scene, jobs.size(), retained >> 10, (total - retained) >> 10);
    if (!retired.empty())
        Oot3dVrSolid::BuildLater([release = std::move(retired)]() mutable { release.clear(); });
}
#endif
void MakeSolid(SolidJob &job, const Oot3dVrSolid::Known &known, const std::vector<Oot3dVrSolid::Triangle> &flat, const std::vector<uint32_t> &numbers,
               const Oot3dVrSolid::Picture &picture, const Oot3dVrSolid::Picture &outline, const std::vector<Oot3dVrSolid::Surface> &room, bool twoSided) {
    const auto started = std::chrono::steady_clock::now();
    std::vector<Oot3dVrSolid::Result> made = MadeOf(known, flat, picture, outline);
    if (known.Grows != nullptr) made.push_back(Oot3dVrSolid::Build(flat, *known.Grows, picture, outline, room, twoSided));
    job.Made = Oot3dVrSolid::PackModel(std::move(made), flat, numbers);
    job.Made.Milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    job.Done.store(true, std::memory_order_release);
}

// A picture as a texture of its own: no texture pack's picture takes its place
struct OwnTexture {
    std::shared_ptr<const std::vector<uint8_t>> Native;
    uint64_t Hash = 0U;
    uint32_t Address = 0U;
    uint16_t Width = 0U, Height = 0U;
    uint8_t Levels = 1U;
};
bool MakeOwnTexture(OwnTexture &own, const Oot3dVrSolid::Picture &picture) {
    if (!picture.Valid() || picture.Width % 8 != 0 || picture.Height % 8 != 0 || !std::has_single_bit(static_cast<uint32_t>(picture.Width)) ||
        !std::has_single_bit(static_cast<uint32_t>(picture.Height)))
        return false;
    own.Width = static_cast<uint16_t>(picture.Width), own.Height = static_cast<uint16_t>(picture.Height);
    auto native = std::make_shared<std::vector<uint8_t>>();
    std::vector<uint8_t> level = picture.Rgba;
    level[0] ^= 1U;   // (never quite one of the game's)
    auto w = static_cast<uint32_t>(picture.Width), h = static_cast<uint32_t>(picture.Height);
    for (own.Levels = 0U;;) {
        const size_t start = native->size();
        native->resize(start + static_cast<size_t>(w) * h * 4U);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                const uint8_t *p = level.data() + (static_cast<size_t>(y) * w + x) * 4U;
                uint8_t *q = native->data() + start + (static_cast<size_t>((y / 8U) * (w / 8U) + x / 8U) * 64U + Morton8(x % 8U, y % 8U)) * 4U;
                q[0] = p[3], q[1] = p[2], q[2] = p[1], q[3] = p[0];
            }
        ++own.Levels;
        if (w < 16U || h < 16U) break;
        std::vector<uint8_t> half(static_cast<size_t>(w / 2U) * (h / 2U) * 4U);
        for (uint32_t y = 0; y < h / 2U; ++y)
            for (uint32_t x = 0; x < w / 2U; ++x)
                for (uint32_t c = 0; c < 4U; ++c) {
                    const auto at = [&](uint32_t dx, uint32_t dy) { return static_cast<uint32_t>(level[(static_cast<size_t>(2U * y + dy) * w + 2U * x + dx) * 4U + c]); };
                    half[(static_cast<size_t>(y) * (w / 2U) + x) * 4U + c] = static_cast<uint8_t>((at(0U, 0U) + at(1U, 0U) + at(0U, 1U) + at(1U, 1U) + 2U) / 4U);
                }
        level = std::move(half), w /= 2U, h /= 2U;
    }
    static std::atomic<uint32_t> count{0U};
    own.Hash = TownGeometryId(HashBytes(*native), 0x4C454146U);
    own.Address = 0xE0000000U + count.fetch_add(1U) % 0xFFU * 0x00100000U;   // None of the 3DS's
    own.Native = std::move(native);
    return true;
}

// What a plant wears, made on the models' own thread: a sheet of leaves and bark painted in the colours of its picture
// - the texture pack's where one is on -, or, for one that is all roots, the picture itself
struct PlantTexture {
    std::atomic<bool> Done{false};
    bool Good = false;
    OwnTexture Made;
};
std::shared_ptr<PlantTexture> PlantTextureOf(const Oot3dNativeGame::Oot3dPicaVulkanTextureBinding &texture, const Oot3dVrSolid::Plant &how, uint64_t pack) {
    static std::map<std::pair<uint64_t, uint64_t>, std::shared_ptr<PlantTexture>> all;
    const bool painted = Oot3dVrSolid::Detail::HasSheet(how);
    auto &made = all[{texture.NativeBaseLevelContentHash, painted ? pack : 0U}];
    if (made != nullptr) return made;
    made = std::make_shared<PlantTexture>();
    const auto native = texture.ResolvedNativeBytes();
    Oot3dVrSolid::BuildLater([to = made, &how, painted, state = texture.State, hash = texture.NativeBaseLevelContentHash, bytes = std::vector<uint8_t>(native.begin(), native.end())] {
        const auto picture = DecodedPicture(state, bytes);
        to->Good = MakeOwnTexture(to->Made, painted ? Oot3dVrSolid::Detail::PaintSheet(how, picture, PackOutlineOf(state, bytes, hash, picture)) : picture);
        to->Done.store(true, std::memory_order_release);
    });
    return made;
}

// A draw of the game's that a model stands in for
struct SolidDraw {
    const Oot3dVrSolid::Known *Known = nullptr;
    std::vector<Oot3dVrSolid::Triangle> Flat;
    std::vector<uint32_t> Numbers;
    Oot3dVrSolid::Box Bounds;
    bool TwoSided = false, Submitted = false, Reported = false, Again = false;
    uint64_t PackFor = 0U;   // the texture pack it was made for, where that may give it another outline
    int Seen = 0;
    // A plant's: what is solid about it, from the room's own draws as they come by. It is made again as more of the
    // room is seen, the one before drawn until then.
    std::vector<Oot3dVrSolid::Surface> Room;
    std::set<uint64_t> Read;
    size_t RoomMade = 0U;
    int Quiet = 0, Made = 0;   // sightings since the room last grew; how often it was made
    std::shared_ptr<SolidJob> Job, Next;
    std::shared_ptr<PlantTexture> Texture, NextTexture;   // a plant's
    // Its picture coordinates for the draw's own scale and matrix
    std::vector<std::shared_ptr<const std::vector<uint8_t>>> Uvs;
    std::vector<std::shared_ptr<const std::vector<uint8_t>>> Colours;   // where the draw has one colour for all of it: that by each corner's
    uint64_t UvKey = 0U, ColourKey = 0U, UvProgram = 0U;
    float UvInputScale = 0.0F;
    std::array<float, 6> UvRows{};
    float UvScale = 0.0F;
    std::vector<bool> Near;
    // The draw's indices less what the models stand in for, for each set of cells near by
    struct Folded {
        std::shared_ptr<const std::vector<uint8_t>> Indices;
        uint64_t Identity = 0U;
        bool Nothing = false;
    };
    std::map<uint64_t, Folded> Sets;
    uint64_t SetsFor = 0U;
};

constexpr double kSolidNear = 800.0, kPlantNear = 1200.0, kSolidLeave = 1.15;   // units; and how much further off it goes again
constexpr float kPlantReach = 240.0F;
constexpr int kPlantLook = 20;    // sightings of a plant's draw while nothing new of the room about it comes by
constexpr int kPlantWait = 600;   // sightings after which one with nothing solid about it is made as it is painted
constexpr int kPlantMost = 12;    // times one plant is made

// The draw's geometry, by the renderer's own name for it or else by what it holds
uint64_t SolidDrawKey(const Oot3dPicaVulkanDrawPlan &plan, int scene, Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *const (&bindings)[4]) {
    uint64_t key = TownGeometryId(plan.Textures.front().NativeBaseLevelContentHash, static_cast<uint64_t>(scene), plan.VertexCount);
    if (plan.GeometryIdentityAvailable) return TownGeometryId(key, plan.GeometryIdentity, plan.GeometryContentVersion);
    for (const auto *binding : bindings)
        if (binding != nullptr) key = HashBytes(binding->ResolvedBytes(), key);
    return TownGeometryId(HashBytes(plan.ResolvedIndexBytes(), key), static_cast<uint64_t>(static_cast<int64_t>(plan.BaseVertex)));
}

std::vector<SolidDraw *> gPlantsLooking;      // those the room is still read for
std::unordered_set<uint64_t> gPlantsOffered;   // the room's draws they all have been shown

// The room's solid triangles near the plants that look for them
void ReadRoomForPlants(Oot3dPicaVulkanDrawPlan &plan, int scene) {
    if (gPlantsLooking.empty()) return;
    // (known by its content alone, a draw is only looked at while a plant waits to be made)
    if (!plan.GeometryIdentityAvailable && std::all_of(gPlantsLooking.begin(), gPlantsLooking.end(), [](const SolidDraw *draw) { return draw->Submitted; })) return;
    Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *bindings[4];
    if (!TownLayout(plan, bindings, plan)) return;
    const uint64_t key = SolidDrawKey(plan, scene, bindings);
    if (gPlantsOffered.size() > 4096U || !gPlantsOffered.insert(key).second) return;
    // What writes its depth and has no cut-out: the game's walls have blending set, too
    if ((FragmentClass(plan) & 6U) != 4U) return;
    const auto positions = bindings[0]->ResolvedBytes();
    const auto indices = plan.ResolvedIndexBytes();
    const size_t count = positions.size() / 12U;
    for (SolidDraw *draw : gPlantsLooking) {
        if (!draw->Read.insert(key).second) continue;
        for (size_t i = 0; i + 6U <= indices.size() && i / 2U + 3U <= plan.VertexCount; i += 6U) {
            uint16_t t[3];
            std::memcpy(t, indices.data() + i, sizeof(t));
            if (t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) continue;
            Oot3dVrSolid::Surface surface{};
            float low[3] = {3.0e38F, 3.0e38F, 3.0e38F}, high[3] = {-3.0e38F, -3.0e38F, -3.0e38F};
            bool valid = true;
            for (size_t c = 0; c < 3U && valid; ++c) {
                const int64_t at = static_cast<int64_t>(t[c]) + plan.BaseVertex;
                valid = at >= 0 && static_cast<size_t>(at) < count;
                if (!valid) break;
                std::memcpy(surface[c].data(), positions.data() + static_cast<size_t>(at) * 12U, 12U);
                for (size_t k = 0; k < 3U; ++k) low[k] = std::min(low[k], surface[c][k]), high[k] = std::max(high[k], surface[c][k]);
            }
            for (size_t k = 0; k < 3U && valid; ++k) valid = low[k] <= draw->Bounds.High[k] + kPlantReach && high[k] >= draw->Bounds.Low[k] - kPlantReach;
            if (valid) draw->Room.push_back(surface), draw->Quiet = 0;
        }
    }
}

// The one colour a draw has for all its vertices, as its vertex program is given it
bool SharedColour(const Oot3dPicaVulkanDrawPlan &plan, float (&colour)[4]) {
    for (const auto &a : plan.VertexAttributes)
        if (a.Location == 2U)
            for (const auto &b : plan.VertexBindings) {
                if (b.Binding != a.Binding || b.InputRate != Oot3dNativeGame::Oot3dPicaVertexInputRate::PerInstance) continue;
                const auto bytes = b.ResolvedBytes();
                if (a.Format != Oot3dPicaVertexFormat::Float || a.ComponentCount != 4U || static_cast<size_t>(a.ByteOffset) + 16U > bytes.size()) return false;
                std::memcpy(colour, bytes.data() + a.ByteOffset, 16U);
                return true;
            }
    return false;
}

void AddSolidModels(Oot3dPicaVulkanDrawPlan &plan, int scene, std::vector<Oot3dPicaVulkanDrawPlan> &extra) {
    static std::unordered_map<uint64_t, SolidDraw> &draws = *new std::unordered_map<uint64_t, SolidDraw>;
    static std::unordered_map<uint64_t, std::shared_ptr<SolidJob>> &jobs = *new std::unordered_map<uint64_t, std::shared_ptr<SolidJob>>;   // by what they are made of
    static int lastScene = -1;
#if defined(__ANDROID__)
    static uint64_t visit = 0;
#endif
    if (scene != lastScene || draws.size() > 512U) {
#if defined(__ANDROID__)
        const bool entering = scene != lastScene;
#endif
        // (another area: the game may load its rooms where these were)
        lastScene = scene;
        gPlantsLooking.clear();
        gPlantsOffered.clear();
        draws.clear();
#if defined(__ANDROID__)
        if (entering) {
            ++visit;
            TrimSolidJobs(jobs, scene);
        }
#endif
    }
    if (!Models3dOn() || scene == 107 || plan.VrNothingDrawn || !SceneryDraw(plan)) return;
    const auto &texture = plan.Textures.front();
    const Oot3dVrSolid::Known *known = texture.NativeBaseLevelContentHashAvailable ? Oot3dVrSolid::Find(texture.NativeBaseLevelContentHash) : nullptr;
    const bool placed = plan.Composition.NativeActorGeometry;   // an object that stands in the area, not part of its rooms
    if (placed && (known == nullptr || !known->Placed())) return;
    if (known == nullptr || !known->Any()) {
        ReadRoomForPlants(plan, scene);
        return;
    }
    if (known->Caps) {
        plan.VrNothingDrawn = true;
        return;
    }
    const bool onWall = known->Grows != nullptr && !known->Grows->Strands.empty();   // a plant painted on a wall, which holds others
    if (onWall) ReadRoomForPlants(plan, scene);
    Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *bindings[4];
    const auto &floats = plan.VertexShader.Uniforms.Floats;
    if (!TownLayout(plan, bindings, plan) || floats.size() <= kUniformTexcoordScale) return;
    // (many have one way of facing for all of it, some one colour)
    float shared[4] = {1.0F, 1.0F, 1.0F, 1.0F};
    if (bindings[2] == nullptr && !SharedColour(plan, shared)) return;
    const float scale = floats[kUniformTexcoordScale][0];
    const auto &rowS = floats[kUniformTexcoordRowS], &rowT = floats[kUniformTexcoordRowT];
    const float determinant = rowS[0] * rowT[1] - rowS[1] * rowT[0];
    if (!(scale > 0.0F) || std::fabs(determinant) < 1.0e-6F) return;

    // (several objects share one mesh: what is near is each one's own)
    const uint64_t mesh = SolidDrawKey(plan, scene, bindings);
    SolidDraw &draw = draws[placed ? TownGeometryId(mesh, plan.Composition.NativeActorIdentity) : mesh];
    if (draw.Known == nullptr) {
        draw.Known = known;
        draw.TwoSided = plan.State.CullMode == Oot3dNativeGame::Oot3dPicaCullMode::KeepAll;
        const auto indices = plan.ResolvedIndexBytes();
        const size_t count = bindings[0]->ResolvedBytes().size() / 12U;
        for (size_t i = 0; i + 6U <= indices.size() && i / 2U + 3U <= plan.VertexCount; i += 6U) {
            uint16_t t[3];
            std::memcpy(t, indices.data() + i, sizeof(t));
            if (t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) continue;   // (folded away)
            Oot3dVrSolid::Triangle triangle{};
            bool valid = true;
            for (size_t c = 0; c < 3U && valid; ++c) {
                const int64_t at = static_cast<int64_t>(t[c]) + plan.BaseVertex;
                valid = at >= 0 && static_cast<size_t>(at) < count;
                if (!valid) break;
                const TownVertex v = ReadTownVertex(bindings, static_cast<size_t>(at));
                std::copy(v.Position, v.Position + 3, triangle[c].Position);
                std::copy(v.Normal, v.Normal + 3, triangle[c].Normal);
                if (bindings[2] != nullptr) std::copy(v.Colour, v.Colour + 4, triangle[c].Colour);
                else std::fill(triangle[c].Colour, triangle[c].Colour + 4, uint8_t{255U});
                const float a = static_cast<float>(v.Uv[0]) * scale, b = static_cast<float>(v.Uv[1]) * scale;
                triangle[c].St[0] = a * rowS[0] + b * rowS[1] + rowS[3];
                triangle[c].St[1] = a * rowT[0] + b * rowT[1] + rowT[3];
            }
            if (!valid) continue;
            if (!onWall || Oot3dVrSolid::Shows(known->Grows->Where, triangle))
                for (const auto &corner : triangle) draw.Bounds.Add(corner.Position);
            draw.Flat.push_back(triangle), draw.Numbers.push_back(static_cast<uint32_t>(i / 6U));
        }
        if (known->Grows != nullptr && !draw.Flat.empty()) gPlantsLooking.push_back(&draw), gPlantsOffered.clear();
    }
    const bool grows = known->Grows != nullptr;
    if (draw.Next != nullptr && draw.Next->Done.load(std::memory_order_acquire)) {
#if defined(__ANDROID__)
        if (draw.Job && draw.Job != draw.Next && draw.Job.use_count() == 2)
            draw.Job->Superseded = true;
#endif
        draw.Job = std::move(draw.Next), draw.Next = nullptr;
        draw.Uvs.clear(), draw.Colours.clear(), draw.Near.clear(), draw.Sets.clear();
        draw.Reported = false;
    }
    if (grows) {
        if (const uint64_t pack = PackNow(); draw.PackFor != pack) {
            draw.PackFor = pack, draw.NextTexture = PlantTextureOf(texture, *known->Grows, pack);
            if (Oot3dVrSolid::FollowsPack(*known->Grows)) draw.Again = draw.Submitted;
        }
        if (draw.NextTexture != nullptr && draw.NextTexture->Done.load(std::memory_order_acquire)) draw.Texture = std::move(draw.NextTexture), draw.NextTexture = nullptr;
    }
    bool make = !draw.Submitted && !draw.Flat.empty();
    const bool cut = !grows, shaped = cut || Oot3dVrSolid::FollowsPack(*known->Grows);   // the texture pack's picture has a say in its shape
    if (cut && !draw.Flat.empty() && draw.Next == nullptr)
        if (const uint64_t pack = PackNow(); draw.PackFor != pack) draw.PackFor = pack, make = true;
    if (grows && !draw.Flat.empty() && draw.Next == nullptr && draw.Made < kPlantMost) {
        make = (!draw.Submitted || draw.Room.size() != draw.RoomMade) && ++draw.Quiet >= kPlantLook;
        if (make && draw.Room.empty() && ++draw.Seen < kPlantWait) make = false;
        make = make || draw.Again;
        draw.Again = false;
    }
    if (make) {
        draw.Submitted = true;
        uint64_t content = HashBytes({reinterpret_cast<const uint8_t *>(draw.Flat.data()), draw.Flat.size() * sizeof(draw.Flat.front())},
                                     texture.NativeBaseLevelContentHash);
        content = HashBytes({reinterpret_cast<const uint8_t *>(draw.Numbers.data()), draw.Numbers.size() * sizeof(uint32_t)}, content);
        uint64_t about = 0U;   // (the room's triangles come in any order)
        for (const auto &surface : draw.Room) about += HashBytes({reinterpret_cast<const uint8_t *>(&surface), sizeof(surface)});
        const uint64_t name = TownGeometryId(content, cut ? draw.PackFor : about, shaped && grows ? draw.PackFor : 0U);
        auto &job = jobs[name];
        auto picture = DecodedPicture(texture.State, texture.ResolvedNativeBytes());
        if (job == nullptr) {
            job = std::make_shared<SolidJob>();
            job->Name = name;
            // In one order: the same room makes the same plant whichever order its triangles were read in, as the name says
            auto room = draw.Room;
            std::sort(room.begin(), room.end());
            Oot3dVrSolid::BuildLater([job, known, flat = draw.Flat, numbers = draw.Numbers, picture = std::move(picture), room = std::move(room),
                                      twoSided = draw.TwoSided, shaped, state = texture.State, hash = texture.NativeBaseLevelContentHash,
                                      bytes = shaped ? std::vector<uint8_t>(texture.ResolvedNativeBytes().begin(), texture.ResolvedNativeBytes().end()) : std::vector<uint8_t>{}] {
                MakeSolid(*job, *known, flat, numbers, picture, shaped ? PackOutlineOf(state, bytes, hash, picture) : Oot3dVrSolid::Picture{}, room, twoSided);
            });
        }
#if defined(__ANDROID__)
        job->LastSceneUse = visit;
        job->Superseded = false;
#endif
        (draw.Job == nullptr ? draw.Job : draw.Next) = job;
        draw.RoomMade = draw.Room.size();
        if ((!grows && !cut) || (grows && ++draw.Made >= kPlantMost)) {
            std::erase(gPlantsLooking, &draw);
            draw.Flat = {}, draw.Numbers = {}, draw.Room = {}, draw.Read = {};
        }
    }
    if (draw.Job == nullptr || !draw.Job->Done.load(std::memory_order_acquire)) return;
    const Oot3dVrSolid::Model &model = draw.Job->Made;
    if (!draw.Reported) {
        draw.Reported = true;
        std::fprintf(stderr, "TRIAEVUM_VR 3D models: scene %d, texture 0x%016llX - %zu triangles in %zu draws, made in %.0f ms\n", scene,
                     static_cast<unsigned long long>(texture.NativeBaseLevelContentHash), model.Triangles, model.Batches.size(), model.Milliseconds);
    }
    if (model.Empty() || (grows && (draw.Texture == nullptr || !draw.Texture->Good))) return;

    // Its picture coordinates as this draw's vertex program reads them
    uint64_t uvKey = 0xCBF29CE484222325ULL;
    for (const float value : {scale, rowS[0], rowS[1], rowS[3], rowT[0], rowT[1], rowT[3]}) {
        uint32_t bits = 0U;
        std::memcpy(&bits, &value, 4U);
        uvKey = (uvKey ^ bits) * 0x100000001B3ULL;
    }
    // The generated model has fixed atlas coordinates. In cinema the source material can animate
    // its UV transform every frame. Keep its inverse-packed coordinates paired with the same
    // forward transform on our draws, without changing the game's own geometry or uniforms.
    const bool reuseModelUv = !placed && draw.UvKey != uvKey && !draw.Uvs.empty() &&
                              draw.UvScale > 0.0F && draw.UvInputScale == scale &&
                              draw.UvProgram == plan.VertexShader.StateKey && Fast::Vr::GameCinema();
    if (draw.Uvs.empty() || (draw.UvKey != uvKey && !reuseModelUv)) {
        const auto raw = [&](const std::array<float, 2> &st) {
            const float s = st[0] - rowS[3], t = st[1] - rowT[3];
            return std::array<float, 2>{(s * rowT[1] - t * rowS[1]) / determinant, (rowS[0] * t - rowT[0] * s) / determinant};
        };
        float most = 0.0F;
        for (const auto &batch : model.Batches)
            for (const auto &st : batch.St)
                for (const float value : raw(st)) most = std::max(most, std::fabs(value));
        draw.UvKey = uvKey;
        draw.UvInputScale = scale;
        draw.UvProgram = plan.VertexShader.StateKey;
        draw.UvRows = {rowS[0], rowS[1], rowS[3], rowT[0], rowT[1], rowT[3]};
        draw.UvScale = most <= scale * 32767.0F ? scale : TexcoordRescalable(plan) ? most * 1.01F / 32767.0F : 0.0F;
        draw.Uvs.clear();
        for (const auto &batch : model.Batches) {
            auto uvs = std::make_shared<std::vector<uint8_t>>(batch.St.size() * 4U);
            for (size_t v = 0; v < batch.St.size() && draw.UvScale > 0.0F; ++v) {
                const auto at = raw(batch.St[v]);
                const int16_t value[2] = {ClampUv(std::round(at[0] / draw.UvScale)), ClampUv(std::round(at[1] / draw.UvScale))};
                std::memcpy(uvs->data() + v * 4U, value, 4U);
            }
            draw.Uvs.push_back(std::move(uvs));
        }
    }
    if (!(draw.UvScale > 0.0F)) return;
    if (bindings[2] == nullptr) {
        const uint64_t key = HashBytes({reinterpret_cast<const uint8_t *>(shared), sizeof(shared)});
        if (draw.Colours.empty() || draw.ColourKey != key) {
            draw.ColourKey = key, draw.Colours.clear();
            for (const auto &batch : model.Batches) {
                auto colours = std::make_shared<std::vector<uint8_t>>(batch.Colours->size() * 4U);
                for (size_t i = 0; i < batch.Colours->size(); ++i) {
                    const float value = shared[i % 4U] * static_cast<float>((*batch.Colours)[i]) / 255.0F;
                    std::memcpy(colours->data() + i * 4U, &value, 4U);
                }
                draw.Colours.push_back(std::move(colours));
            }
        }
    }

    // Named by what it is, not by when it was made: the renderer still has it when Link comes back to the area
    uint32_t uvScale = 0U;
    std::memcpy(&uvScale, &draw.UvScale, 4U);
    const uint64_t drawn = TownGeometryId(TownGeometryId(draw.Job->Name, draw.UvKey, uvScale), bindings[2] == nullptr ? draw.ColourKey : 0U);

    // What is near by: a cell's fine parts from there on, its flat ones beyond
    float eye[3] = {0.0F, 0.0F, 0.0F};
    const bool known3 = Oot3dNativeGame::Oot3dPicaVulkanDrawCameraPosition(plan, eye);
    const double reach = known->Grows != nullptr ? kPlantNear : kSolidNear;
    draw.Near.resize(model.Cells.size(), false);
    uint64_t set = 0U;
    for (size_t c = 0; c < model.Cells.size(); ++c) {
        const auto &cell = model.Cells[c];
        if (cell.Bounds.Low[0] > cell.Bounds.High[0]) continue;
        draw.Near[c] = !known3 || cell.Bounds.Away(eye) < (draw.Near[c] ? reach * kSolidLeave : reach);
        if (draw.Near[c]) set |= uint64_t{1} << c;
    }
    size_t shown = 0U;
    for (const auto &batch : model.Batches) shown += batch.Shown == Oot3dVrSolid::Batch::Kind::Always || draw.Near[batch.Cell] ? 1U : 0U;
    uint64_t next = plan.SubmissionId + 1U;
    for (const auto &other : extra)
        if (other.SubmissionId >= next && other.SubmissionId < plan.SubmissionId + Oot3dNativeGame::kOot3dPicaSubmissionIdStep) next = other.SubmissionId + 1U;
    if (next + shown > plan.SubmissionId + Oot3dNativeGame::kOot3dPicaSubmissionIdStep) return;   // (no numbers left for them: the flat one)

    // As the game gave it, before its own triangles are folded away
    Oot3dPicaVulkanDrawPlan shell = plan;
    shell.IndexBytes.clear();
    const uint64_t source = plan.IndexContentVersionAvailable ? plan.IndexContentVersion : 0U;
    if (draw.SetsFor != source || draw.Sets.size() > 64U) draw.Sets.clear(), draw.SetsFor = source;
    auto &folded = draw.Sets[set];
    if (folded.Indices == nullptr) {
        const auto indices = plan.ResolvedIndexBytes();
        auto bytes = std::make_shared<std::vector<uint8_t>>(indices.begin(), indices.end());
        const auto fold = [&](uint32_t number) {
            const size_t at = static_cast<size_t>(number) * 6U;
            if (at + 6U > bytes->size()) return;
            std::memcpy(bytes->data() + at + 2U, bytes->data() + at, 2U);
            std::memcpy(bytes->data() + at + 4U, bytes->data() + at, 2U);
        };
        for (const uint32_t number : model.Replaced) fold(number);
        for (size_t c = 0; c < model.Cells.size(); ++c)
            if (draw.Near[c])
                for (const uint32_t number : model.Cells[c].Far) fold(number);
        folded.Nothing = true;
        for (size_t i = 0; i + 6U <= bytes->size() && i / 2U + 3U <= plan.VertexCount && folded.Nothing; i += 6U) {
            uint16_t t[3];
            std::memcpy(t, bytes->data() + i, sizeof(t));
            folded.Nothing = t[0] == t[1] || t[1] == t[2] || t[0] == t[2];
        }
        folded.Identity = HashBytes(*bytes);
        folded.Indices = std::move(bytes);
    }
    plan.IndexBytes.clear();
    plan.SharedIndexBytes = folded.Indices;
    if (plan.IndexContentVersionAvailable) plan.IndexContentVersion = TownGeometryId(folded.Identity, 11U);
    if (plan.GeometryIdentityAvailable) plan.GeometryIdentity = TownGeometryId(plan.GeometryIdentity, folded.Identity, 11U);
    plan.VrNothingDrawn = folded.Nothing;

    for (size_t b = 0; b < model.Batches.size(); ++b) {
        const auto &batch = model.Batches[b];
        const bool backing = batch.Shown == Oot3dVrSolid::Batch::Kind::Backing;
        if (batch.Shown != Oot3dVrSolid::Batch::Kind::Always && !draw.Near[batch.Cell]) continue;
        Oot3dPicaVulkanDrawPlan copy = shell;
        Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *own[4];
        if (!TownLayout(copy, own, copy)) return;
        const Oot3dVrSolid::SharedBytes streams[4] = {batch.Positions, batch.Normals, batch.Colours, draw.Uvs[b]};
        for (size_t k = 0; k < 4U; ++k) {
            if (own[k] == nullptr) continue;
            own[k]->Bytes.clear();
            own[k]->SharedBytes = streams[k];
            own[k]->ContentVersion = 0U;
            own[k]->ContentVersionAvailable = false;
        }
        if (own[2] == nullptr) {   // the shared colour, each vertex with its own shade of it
            uint8_t number = 0U;
            for (const auto &binding : copy.VertexBindings) number = std::max(number, static_cast<uint8_t>(binding.Binding + 1U));
            Oot3dNativeGame::Oot3dPicaVulkanVertexBinding colours;
            colours.Binding = number, colours.ByteStride = 16U;
            colours.SharedBytes = draw.Colours[b];
            copy.VertexBindings.push_back(std::move(colours));
            for (auto &attribute : copy.VertexAttributes)
                if (attribute.Location == 2U) attribute.Binding = number, attribute.ByteOffset = 0U;
        }
        if (reuseModelUv) {
            auto &s = copy.VertexShader.Uniforms.Floats[kUniformTexcoordRowS];
            auto &t = copy.VertexShader.Uniforms.Floats[kUniformTexcoordRowT];
            s[0] = draw.UvRows[0], s[1] = draw.UvRows[1], s[3] = draw.UvRows[2];
            t[0] = draw.UvRows[3], t[1] = draw.UvRows[4], t[3] = draw.UvRows[5];
        }
        copy.VertexShader.Uniforms.Floats[kUniformTexcoordScale][0] = draw.UvScale;
        copy.SharedIndexBytes = batch.Indices;
        copy.IndicesAre16Bit = true;
        copy.BaseVertex = 0;
        copy.VertexCount = batch.IndexCount;
        const uint64_t identity = TownGeometryId(drawn, b, 12U);
        copy.IndexContentVersion = identity;
        copy.GeometryIdentity = identity;
        copy.GeometryContentVersion = 1U;
        copy.IndexContentVersionAvailable = copy.GeometryIdentityAvailable = TownGeometryIds();
        copy.SubmissionId = next++;
        // (of objects with one mesh, each piece is known from frame to frame by whose it is)
        if (placed && plan.Composition.TemporalIdentity.Available()) copy.Composition.TemporalIdentity.Part = TownGeometryId(plan.Composition.TemporalIdentity.Part, b, 13U);
        else copy.Composition.TemporalIdentity = {};
        copy.Composition.GrowsNoGrass = true;
        copy.VrNothingDrawn = false;
        copy.VrMarket.reset();
        copy.VrBoundsAvailable = true;
        std::copy(batch.Bounds.Low, batch.Bounds.Low + 3, copy.VrBoundsMin);
        std::copy(batch.Bounds.High, batch.Bounds.High + 3, copy.VrBoundsMax);
        if (!backing) {
            copy.VrSolid = true;
            if (known->Grows == nullptr) copy.State.CullMode = SolidCull(copy.State.CullMode);   // (a leaf is one sheet, seen from both sides)
            if (draw.Texture != nullptr) {
                auto &binding = copy.Textures.front();
                const OwnTexture &made = draw.Texture->Made;
                binding.State.Format = 0U;   // RGBA8
                binding.State.Width = made.Width, binding.State.Height = made.Height;
                binding.State.PhysicalAddress = made.Address;
                binding.State.MinMipLevel = 0U, binding.State.MaxMipLevel = static_cast<uint8_t>(made.Levels - 1U);
                binding.NativeBytes.clear();
                binding.SharedNativeBytes = made.Native;
                binding.NativeContentHash = binding.NativeBaseLevelContentHash = made.Hash;
                binding.NativeContentHashAvailable = binding.NativeBaseLevelContentHashAvailable = true;
                binding.CopyReferences.clear();
            }
        }
        extra.push_back(std::move(copy));
    }
}

} // namespace

void UpdateVrTownMusic(oot3d::recomp::a32::MemoryBus &memory) {
    static int written = -1;          // the volume last set (-1: the game's own)
    static int writtenScene = -1;
    static bool lowered = false;      // the scale left below full by this code (kept through a scene change, restored after it)
    uint32_t play = 0U, player = 0U, gameMode = 1U, positionBits[3] = {};
    uint16_t sceneBits = 0xFFFFU;
    uint8_t kind = 0U, running = 0U, trigger = 0U;
    const bool inPlay = TownSeamlessOn() && memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read8(play + 0x100U, &kind) &&
                        kind == 3U && memory.Read8(play + 0x101U, &running) && running == 2U &&
                        memory.Read16(play + kPlaySceneNumberField, &sceneBits) && memory.Read8(play + kPlayTransitionTrigger, &trigger) &&
                        memory.Read32(kSaveGameModeField, &gameMode) && gameMode == 0U;
    const int scene = inPlay ? static_cast<int16_t>(sceneBits) : -1;
    // A scene change under way - the game fades its music itself - or another scene: left to the game, the
    // lowered scale given back in full once the next scene plays - left low, the Temple of Time's own
    // music inside would be as quiet as its courtyard
    if (scene != gMergedScene || scene < 0 || trigger != 0U || !memory.Read32(play + kPlayerPointer, &player) || player == 0U ||
        !memory.Read32(player + 0x28U, &positionBits[0]) || !memory.Read32(player + 0x30U, &positionBits[2])) {
        if (lowered && trigger == 0U && inPlay) {
            SetVolumeScale(memory, 0U, 0U, 127, 10U);
            lowered = false;
        }
        written = -1;
        return;
    }
    // The courtyard's edge: where its road leaves the Market's (x 1060, z -527 in the Market's frame) - full
    // from 600 units off (the square), nothing there and in the courtyard past it, smoothly between
    const float x = std::bit_cast<float>(positionBits[0]), z = std::bit_cast<float>(positionBits[2]);
    const float distance = x >= 1060.0F ? 0.0F : std::hypot(x - 1060.0F, z + 527.0F);
    const float t = std::clamp((distance - 40.0F) / 560.0F, 0.0F, 1.0F);
    const int volume = static_cast<int>(std::lround(127.0F * t * t * (3.0F - 2.0F * t)));
    if (written < 0 || writtenScene != scene || std::abs(volume - written) >= 2 || (volume != written && (volume == 0 || volume == 127))) {
        // The first in a scene at once: the game has just set it to full for its music's start
        SetVolumeScale(memory, 0U, 0U, volume, written < 0 || writtenScene != scene ? 0U : 4U);
        written = volume;
        writtenScene = scene;
        lowered = volume < 127;
    }
    // TRIAEVUM_VR_TOWN_MUSIC_TRACE=1: the music, the distance and the scale twice a second
    static const bool trace = std::getenv("TRIAEVUM_VR_TOWN_MUSIC_TRACE") != nullptr;
    static auto next = std::chrono::steady_clock::time_point{};
    if (trace && std::chrono::steady_clock::now() >= next) {
        next = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        uint32_t seq = 0xFFFFFFFFU, pointer = 0U, current = 0U;
        if (memory.Read32(kSeqPlayers, &pointer) && pointer != 0U) (void)memory.Read32(pointer + 0x9CU, &seq);
        (void)memory.Read32(kVolumeScales, &current);
        std::fprintf(stderr, "TRIAEVUM_VR town music: scene %d, music 0x%X, Link at %.0f %.0f, %.0f units from the courtyard: "
                             "volume %d (scale now %.2f)\n", scene, seq, x, z, distance, volume, std::bit_cast<float>(current));
    }
}

// The child's Hylian Shield in his hand is his back's mesh of it, which carries his sword's sheath and
// the sheathed sword's hilt: those two draws of Link's - by their textures (the sheath's 32 x 64, the
// hilt's 64 x 32) - are left out while he holds it.
bool VrHeldShieldSheath(const Oot3dPicaVulkanDrawPlan &plan) {
    if (!VrBigShieldUp() || !plan.Composition.NativeActorGeometry || (plan.Composition.NativeActorIdentity >> 32U) != 0U ||
        plan.Textures.empty())
        return false;
    const uint64_t texture = plan.Textures.front().NativeContentHash;
    return texture == 0x211F2B59320076D8ULL || texture == 0x7B347618078E8216ULL;
}

bool VrTownTestHidden(const Oot3dPicaVulkanDrawPlan &plan) {
    if (VrHeldShieldSheath(plan)) return true;
    static const std::set<uint64_t> hidden = [] {
        std::set<uint64_t> ids;
        if (const char *value = std::getenv("TRIAEVUM_VR_TEST_NO_ACTORS")) {
            std::string text = value;
            for (size_t at = 0; at < text.size();) {
                const size_t comma = text.find(',', at);
                const std::string part = text.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
                if (!part.empty()) ids.insert(std::strtoull(part.c_str(), nullptr, 16));
                if (comma == std::string::npos) break;
                at = comma + 1;
            }
        }
        return ids;
    }();
    return !hidden.empty() && plan.Composition.NativeActorGeometry &&
           hidden.contains(plan.Composition.NativeActorIdentity >> 32U);
}

// The ruined Entrance's two garden fences are its edit's own, modelled in Blender. The game's - a panel each, seen from
// one side only - would come back as a model of its own through them where its draw is left to the game (gTownUnhosted).
void HideRuinedGardenFences(Oot3dPicaVulkanDrawPlan &plan, int scene) {
    if (scene != 29 || plan.VertexCount != 24U || plan.Textures.empty() ||
        plan.Textures.front().NativeContentHash != 0x8F5E1CC80E4BDE5CULL || !RoomDraw(plan) || !VrTownRebuild())
        return;
    for (const auto &link : TownLinks())
        if (link.Host == scene && link.Override) plan.VrNothingDrawn = true;
}

void VrTownMeshes(Oot3dPicaVulkanDrawPlan &plan, oot3d::recomp::a32::MemoryBus &memory,
                  std::vector<Oot3dPicaVulkanDrawPlan> &extra) {
    // The fences' and ladders' texture packs' pictures: a model shows what lies under their clear texels
    static const bool filled = [] {
        std::unordered_set<uint64_t> textures;
        for (const auto &recipe : Oot3dVrSolid::Recipes()) textures.insert(recipe.Texture);
        ::Oot3d::Renderer::AzaharTexturePackRuntime::Instance().FillClearTexelsOf(std::move(textures));
        return true;
    }();
    (void)filled;
    static const char *const traceFolder = std::getenv("TRIAEVUM_VR_MESH_TRACE");
    // TRIAEVUM_VR_TOWN_WALLS=0: none added (comparisons)
    const bool walls = VrTownRebuild();
    if (plan.CompositionDomain != Oot3dNativeGame::Oot3dPicaCompositionDomain::Scene) return;
    const int scene = VrCurrentScene(memory);
    if (scene < 0) return;
    // In the joined Market: the eyes leave out what is wholly behind one of the Temple courtyard's walls (before the
    // pieces are added: they are copies of this draw)
    plan.VrCourtWalls = scene >= 32 && scene <= 34 && gMergedScene == scene ? CourtWallChecked(scene) : uint8_t{0};
    if (traceFolder != nullptr) TraceMesh(plan, scene, traceFolder);
    // TRIAEVUM_VR_TOWN_DUMP=1: this scene's room meshes written for its neighbours (with the walls
    // added here, without what its own neighbours add)
    static const bool dump = std::getenv("TRIAEVUM_VR_TOWN_DUMP") != nullptr;
    if (walls && Fast::Vr::CurrentSettings().View == Fast::Vr::ViewMode::FirstPerson) {
        if (!dump) {
            JoinMoat(plan, scene);
            const uint64_t used = AddTownBackdrops(plan, scene, extra);
            AddTownNeighbours(plan, scene, used, extra);
        }
        if (!dump) HideTownStandIns(plan, scene);
    }
    // What is always added - Link's house's ceiling, the fountain's basin - and, with the first-person town,
    // its pieces
    if (Fast::Vr::CurrentSettings().View == Fast::Vr::ViewMode::FirstPerson) {
        // A draw folded away whole draws nothing only if no triangles are added to it here
        const uint32_t before = plan.VertexCount;
        const auto *beforeIndices = plan.SharedIndexBytes.get();
        if (dump || !walls || !TownDrawReplaced(plan, scene)) AddTownPieces(plan, scene);
        else if (gTownOwnBoxes.contains(scene)) AddTownPieces(plan, scene, true);
        if (plan.VertexCount != before || plan.SharedIndexBytes.get() != beforeIndices) plan.VrNothingDrawn = false;
        if (!dump) TintFountainWater(plan, scene);
        if (!dump) {
            HideRuinedGardenFences(plan, scene);
            AddSolidModels(plan, scene, extra);
        }
    }
    if (dump) DumpTownDraw(plan, scene);
}

} // namespace Oot3dA32Window
