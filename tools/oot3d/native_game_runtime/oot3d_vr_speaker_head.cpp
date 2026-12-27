// VR first person: where a character's head is, from its own model (oot3d_vr_speaker_head.h)
#include "oot3d_vr_speaker_head.h"

#include "oot3d/actor.h"
#include "oot3d/actor_spawn.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <vector>

namespace Oot3dA32Window {
namespace {

using oot3d::recomp::a32::MemoryBus;
using Point = std::array<float, 3>;
using Matrix = std::array<float, 12>;   // 3 x 4, by rows

// An actor's animated skeleton: its model, two pointers into itself (by which it is known), its posed skeleton
constexpr uint32_t kFirstMember = 0x1A4U;   // An actor's own data starts here
constexpr uint32_t kAnimeModel = 0x00U, kAnimeSelf = 0x14U, kAnimeInside = 0x20U, kAnimeHandle = 0x28U, kAnimeBones = 0x74U;
constexpr uint32_t kHandleSkeleton = 0x04U, kSkeletonWorld = 0x14U, kMatrixSize = 0x30U;

// The model file (version 6)
constexpr uint32_t Tag(const char (&name)[5]) {
    return static_cast<uint32_t>(name[0]) | static_cast<uint32_t>(name[1]) << 8U | static_cast<uint32_t>(name[2]) << 16U |
           static_cast<uint32_t>(name[3]) << 24U;
}
constexpr uint32_t kBones = 0x24U, kMeshes = 0x30U, kVertices = 0x38U, kIndices = 0x3CU;
constexpr uint32_t kBoneSize = 0x28U, kAttributeSize = 0x1CU;
constexpr uint32_t kPositions = 0U, kBoneIndices = 6U, kBoneWeights = 7U;   // Of a shape's eight attributes
constexpr uint32_t kMostBones = 64U, kMostShapes = 128U, kMostPoints = 20000U;

struct Reader {
    MemoryBus &Memory;
    bool Good = true;
    uint32_t U32(uint32_t address) {
        uint32_t value = 0U;
        Good = Good && Memory.Read32(address, &value);
        return value;
    }
    uint16_t U16(uint32_t address) {
        uint16_t value = 0U;
        Good = Good && Memory.Read16(address, &value);
        return value;
    }
    uint8_t U8(uint32_t address) {
        uint8_t value = 0U;
        Good = Good && Memory.Read8(address, &value);
        return value;
    }
    float F32(uint32_t address) {
        const float value = std::bit_cast<float>(U32(address));
        Good = Good && std::isfinite(value);
        return Good ? value : 0.0F;
    }
    // A number of one of the vertex types
    float Number(uint32_t address, uint32_t type, uint32_t index) {
        switch (type) {
            case 0x1400U: return static_cast<float>(static_cast<int8_t>(U8(address + index)));
            case 0x1401U: return static_cast<float>(U8(address + index));
            case 0x1402U: return static_cast<float>(static_cast<int16_t>(U16(address + index * 2U)));
            case 0x1403U: return static_cast<float>(U16(address + index * 2U));
            case 0x1406U: return F32(address + index * 4U);
            default: Good = false; return 0.0F;
        }
    }
};

uint32_t NumberSize(uint32_t type) { return type <= 0x1401U ? 1U : type <= 0x1403U ? 2U : 4U; }

Point Apply(const Matrix &m, const Point &p) {
    Point out;
    for (size_t row = 0; row < 3U; ++row)
        out[row] = m[row * 4U] * p[0] + m[row * 4U + 1U] * p[1] + m[row * 4U + 2U] * p[2] + m[row * 4U + 3U];
    return out;
}

Matrix Multiply(const Matrix &a, const Matrix &b) {
    Matrix out;
    for (size_t row = 0; row < 3U; ++row)
        for (size_t column = 0; column < 4U; ++column)
            out[row * 4U + column] = a[row * 4U] * b[column] + a[row * 4U + 1U] * b[4U + column] + a[row * 4U + 2U] * b[8U + column] +
                                     (column == 3U ? a[row * 4U + 3U] : 0.0F);
    return out;
}

bool Invert(const Matrix &m, Matrix *out) {
    const float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
    const float whole = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (!(std::fabs(whole) > 1.0e-12F)) return false;
    const float s = 1.0F / whole;
    Matrix &o = *out;
    o = {(e * i - f * h) * s, (c * h - b * i) * s, (b * f - c * e) * s, 0.0F, (f * g - d * i) * s, (a * i - c * g) * s,
         (c * d - a * f) * s, 0.0F, (d * h - e * g) * s, (b * g - a * h) * s, (a * e - b * d) * s, 0.0F};
    for (size_t row = 0; row < 3U; ++row) o[row * 4U + 3U] = -(o[row * 4U] * m[3] + o[row * 4U + 1U] * m[7] + o[row * 4U + 2U] * m[11]);
    return true;
}

// A bone's place in the resting model: its size, its turns about x, then y, then z, its offset from its parent
Matrix BoneMatrix(Reader &read, uint32_t bone) {
    float n[9];
    for (uint32_t index = 0; index < 9U; ++index) n[index] = read.F32(bone + 4U + index * 4U);
    const float cx = std::cos(n[3]), sx = std::sin(n[3]), cy = std::cos(n[4]), sy = std::sin(n[4]), cz = std::cos(n[5]), sz = std::sin(n[5]);
    return {cz * cy * n[0], (cz * sy * sx - sz * cx) * n[1], (cz * sy * cx + sz * sx) * n[2], n[6],
            sz * cy * n[0], (sz * sy * sx + cz * cx) * n[1], (sz * sy * cx - cz * sx) * n[2], n[7],
            -sy * n[0],     cy * sx * n[1],                  cy * cx * n[2],                  n[8]};
}

struct Head {
    uint32_t Bone = 0U;
    std::vector<Point> Points;   // The outermost ones, the bone's own space
};

// The head of a model: the bone whose part stands highest of those in the middle of the resting model, sideways - what
// the hands hold may stand higher
std::optional<Head> FindHead(MemoryBus &memory, uint32_t file, uint32_t posedBones) {
    Reader read{memory};
    if (read.U32(file) != Tag("cmb ") || read.U32(file + 8U) != 6U) return std::nullopt;
    const uint32_t skeleton = file + read.U32(file + kBones), meshes = file + read.U32(file + kMeshes);
    const uint32_t vertices = file + read.U32(file + kVertices), indices = file + read.U32(file + kIndices);
    if (!read.Good || read.U32(skeleton) != Tag("skl ") || read.U32(meshes) != Tag("sklm") || read.U32(vertices) != Tag("vatr"))
        return std::nullopt;
    const uint32_t bones = read.U32(skeleton + 8U);
    if (!read.Good || bones == 0U || bones > kMostBones || posedBones > bones) return std::nullopt;
    std::vector<Matrix> rest(bones), back(bones);
    std::vector<bool> turned(bones);
    for (uint32_t bone = 0; bone < bones; ++bone) {
        const uint32_t entry = skeleton + 0x10U + bone * kBoneSize;
        const uint32_t parent = read.U16(entry + 2U);
        rest[bone] = BoneMatrix(read, entry);
        if (parent < bone) rest[bone] = Multiply(rest[parent], rest[bone]);
        turned[bone] = Invert(rest[bone], &back[bone]);
    }
    const uint32_t shapes = meshes + read.U32(meshes + 12U);
    const uint32_t shapeCount = read.U32(shapes + 8U);
    if (!read.Good || read.U32(shapes) != Tag("shp ") || shapeCount > kMostShapes) return std::nullopt;
    uint32_t base[8];
    for (uint32_t index = 0; index < 8U; ++index) base[index] = vertices + read.U32(vertices + 0x10U + index * 8U);

    std::vector<std::vector<Point>> parts(bones);
    uint32_t total = 0U;
    for (uint32_t index = 0; index < shapeCount; ++index) {
        const uint32_t shape = shapes + read.U16(shapes + 0x10U + index * 2U);
        if (!read.Good || read.U32(shape) != Tag("sepd")) return std::nullopt;
        const uint32_t together = read.U16(shape + 0x104U);   // Bones to a vertex
        if (together > 4U) return std::nullopt;
        const auto value = [&](uint32_t attribute, uint32_t vertex, uint32_t size, uint32_t component) {
            const uint32_t entry = shape + 0x24U + attribute * kAttributeSize;
            if (read.U16(entry + 0x0AU) == 1U) return read.F32(entry + 0x0CU + component * 4U);   // The same for all
            const uint32_t type = read.U16(entry + 8U);
            return read.Number(base[attribute] + read.U32(entry) + vertex * size * NumberSize(type), type, component) * read.F32(entry + 4U);
        };
        const uint32_t sets = read.U16(shape + 8U);
        for (uint32_t set = 0; set < sets && read.Good; ++set) {
            const uint32_t group = shape + read.U16(shape + 0x108U + set * 2U);
            if (read.U32(group) != Tag("prms")) return std::nullopt;
            const uint32_t mode = read.U16(group + 0x0CU), tableSize = read.U16(group + 0x0EU);   // One bone, one to a vertex, several
            const uint32_t table = group + read.U32(group + 0x10U), list = group + read.U32(group + 0x14U);
            const uint32_t type = read.U32(list + 0x10U), count = read.U16(list + 0x14U), first = read.U16(list + 0x16U);
            if (!read.Good || read.U32(list) != Tag("prm ") || (type != 0x1401U && type != 0x1403U) || tableSize == 0U) return std::nullopt;
            std::vector<uint32_t> used(count);
            for (uint32_t at = 0; at < count; ++at)
                used[at] = static_cast<uint32_t>(read.Number(indices + first * 2U, type, at));
            std::sort(used.begin(), used.end());
            used.erase(std::unique(used.begin(), used.end()), used.end());
            for (const uint32_t vertex : used) {
                if (!read.Good || ++total > kMostPoints) return std::nullopt;
                Point point = {value(kPositions, vertex, 3U, 0U), value(kPositions, vertex, 3U, 1U), value(kPositions, vertex, 3U, 2U)};
                uint32_t entry = 0U;
                if (mode != 0U) {
                    uint32_t strongest = 0U;
                    if (mode == 2U)
                        for (uint32_t one = 1; one < together; ++one)
                            if (value(kBoneWeights, vertex, together, one) > value(kBoneWeights, vertex, together, strongest)) strongest = one;
                    entry = static_cast<uint32_t>(std::lround(std::max(0.0F, value(kBoneIndices, vertex, std::max(1U, together), strongest))));
                }
                if (entry >= tableSize) return std::nullopt;
                const uint32_t bone = read.U16(table + entry * 2U);
                if (!read.Good || bone >= bones) return std::nullopt;
                if (mode == 2U) {   // As the resting model has it
                    if (!turned[bone]) continue;
                    point = Apply(back[bone], point);
                }
                parts[bone].push_back(point);
            }
        }
    }
    if (!read.Good) return std::nullopt;

    struct Extent { float Left, Right, Low, High; };
    std::vector<Extent> extents(bones, Extent{1.0e9F, -1.0e9F, 1.0e9F, -1.0e9F});
    float low = 1.0e9F, high = -1.0e9F;
    for (uint32_t bone = 0; bone < posedBones; ++bone)
        for (const Point &point : parts[bone]) {
            const Point at = Apply(rest[bone], point);
            auto &extent = extents[bone];
            extent = {std::min(extent.Left, at[0]), std::max(extent.Right, at[0]), std::min(extent.Low, at[1]), std::max(extent.High, at[1])};
            low = std::min(low, at[1]), high = std::max(high, at[1]);
        }
    const float tall = high - low;
    if (!(tall > 0.0F)) return std::nullopt;
    int found = -1;
    for (uint32_t bone = 0; bone < posedBones; ++bone) {
        const auto &extent = extents[bone];
        if (parts[bone].empty() || std::fabs(extent.Left + extent.Right) * 0.5F > 0.08F * tall || extent.High - extent.Low < 0.05F * tall) continue;
        if (found < 0 || extent.High > extents[found].High) found = static_cast<int>(bone);
    }
    if (found < 0) return std::nullopt;

    // Of its points, those furthest out in some direction are enough to find its top in any pose
    Head head;
    head.Bone = static_cast<uint32_t>(found);
    const auto &points = parts[found];
    std::vector<size_t> kept;
    constexpr int kRings = 8, kAround = 16;
    for (int ring = 0; ring <= kRings; ++ring) {
        const float up = std::cos(3.14159265F * static_cast<float>(ring) / kRings), out = std::sqrt(std::max(0.0F, 1.0F - up * up));
        for (int step = 0; step < (ring == 0 || ring == kRings ? 1 : kAround); ++step) {
            const float angle = 6.2831853F * static_cast<float>(step) / kAround;
            const float way[3] = {out * std::cos(angle), up, out * std::sin(angle)};
            const auto along = [&](const Point &p) { return p[0] * way[0] + p[1] * way[1] + p[2] * way[2]; };
            kept.push_back(static_cast<size_t>(std::max_element(points.begin(), points.end(), [&](const Point &a, const Point &b) {
                                                   return along(a) < along(b);
                                               }) - points.begin()));
        }
    }
    std::sort(kept.begin(), kept.end());
    kept.erase(std::unique(kept.begin(), kept.end()), kept.end());
    for (const size_t index : kept) head.Points.push_back(points[index]);
    return head;
}

// The next animated skeleton in an actor's own data, from an address on; 0 with none left
uint32_t NextAnime(MemoryBus &memory, uint32_t from, uint32_t end) {
    for (uint32_t at = from; at + kAnimeBones < end; at += 4U) {
        uint32_t self = 0U, inside = 0U;
        if (memory.Read32(at + kAnimeSelf, &self) && self == at && memory.Read32(at + kAnimeInside, &inside) && inside == at + 8U) return at;
    }
    return 0U;
}

// The heads of the models asked about last: a talk is with one character for many pictures
const std::optional<Head> &KnownHead(MemoryBus &memory, uint32_t model, uint32_t file, uint32_t bones) {
    struct Known {
        uint32_t Model = 0U, File = 0U, Bones = 0U;
        std::optional<Head> Found;
    };
    static std::array<Known, 4> known;
    static size_t next = 0U;
    for (const Known &one : known)
        if (one.Model == model && one.File == file && one.Bones == bones) return one.Found;
    Known &one = known[next++ % known.size()];
    one = {model, file, bones, FindHead(memory, file, bones)};
    return one.Found;
}

// The head as one skeleton has it now
std::optional<VrActorHead> PosedHead(MemoryBus &memory, uint32_t anime, float actorSize) {
    Reader read{memory};
    const uint32_t model = read.U32(anime + kAnimeModel), handle = read.U32(anime + kAnimeHandle), bones = read.U8(anime + kAnimeBones);
    if (!read.Good || model == 0U || handle == 0U) return std::nullopt;
    const uint32_t file = read.U32(model), skeleton = read.U32(handle + kHandleSkeleton);
    if (!read.Good || file == 0U || skeleton == 0U) return std::nullopt;
    const auto &known = KnownHead(memory, model, file, bones);
    const uint32_t matrices = read.U32(skeleton + kSkeletonWorld);
    if (!known || !read.Good || matrices == 0U) return std::nullopt;
    Matrix matrix;
    for (uint32_t index = 0; index < 12U; ++index) matrix[index] = read.F32(matrices + known->Bone * kMatrixSize + index * 4U);
    // A skeleton no picture has posed yet has places of its own, not the actor's size
    const float across = std::hypot(matrix[0], matrix[4], matrix[8]);
    if (!read.Good || !(across > actorSize * 0.1F && across < actorSize * 10.0F)) return std::nullopt;
    Point low = {1.0e9F, 1.0e9F, 1.0e9F}, high = {-1.0e9F, -1.0e9F, -1.0e9F};
    for (const Point &point : known->Points) {
        const Point at = Apply(matrix, point);
        for (size_t axis = 0; axis < 3U; ++axis) low[axis] = std::min(low[axis], at[axis]), high[axis] = std::max(high[axis], at[axis]);
    }
    VrActorHead head;
    for (size_t axis = 0; axis < 3U; ++axis) {
        head.Middle[axis] = 0.5F * (low[axis] + high[axis]);
        if (!std::isfinite(head.Middle[axis])) return std::nullopt;
    }
    head.Bottom = low[1], head.Top = high[1];
    if (!(head.Top - head.Bottom > 0.5F)) return std::nullopt;
    return head;
}

} // namespace

std::optional<VrActorHead> ReadVrActorHead(MemoryBus &memory, uint32_t actor) {
    Reader read{memory};
    const uint32_t overlay = read.U32(actor + offsetof(Oot3dActor, overlayEntry));
    if (!read.Good || overlay == 0U) return std::nullopt;
    const uint32_t profile = read.U32(overlay + offsetof(Oot3dActorOverlayEntry, profile));
    if (!read.Good || profile == 0U) return std::nullopt;
    const uint32_t size = read.U32(profile + offsetof(Oot3dActorProfile, instanceSize));
    float look[3];
    for (uint32_t axis = 0; axis < 3U; ++axis) look[axis] = read.F32(actor + offsetof(Oot3dActor, focusPos) + axis * 4U);
    const float actorSize = read.F32(actor + offsetof(Oot3dActor, scale));
    if (!read.Good || size < kFirstMember || size > 0x8000U) return std::nullopt;
    // Some have a skeleton for each thing they do (flying, perched): the one posed where the actor is looked at
    std::optional<VrActorHead> best;
    float nearest = 0.0F;
    for (uint32_t anime = NextAnime(memory, actor + kFirstMember, actor + size); anime != 0U; anime = NextAnime(memory, anime + 4U, actor + size)) {
        const auto head = PosedHead(memory, anime, actorSize);
        if (!head) continue;
        const float away = std::hypot(head->Middle[0] - look[0], head->Middle[1] - look[1], head->Middle[2] - look[2]);
        if (!best || away < nearest) best = head, nearest = away;
    }
    return best;
}

} // namespace Oot3dA32Window
