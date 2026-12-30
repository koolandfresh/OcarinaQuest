// The 3D models of the game's flat scenery (oot3d_vr_solid_scenery.h, oot3d_vr_solid_plants.h) as they are drawn: in
// batches a draw can hold, each with the box it lies in, what is shown only from nearby apart from what always is.
#pragma once

#include "oot3d_vr_solid_plants.h"
#include "oot3d_vr_solid_scenery.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(__ANDROID__)
#include <sys/resource.h>
#endif

namespace Oot3dVrSolid {

using SharedBytes = std::shared_ptr<const std::vector<uint8_t>>;

struct Box {
    float Low[3] = {3.0e38F, 3.0e38F, 3.0e38F}, High[3] = {-3.0e38F, -3.0e38F, -3.0e38F};
    void Add(const float (&p)[3]) {
        for (int k = 0; k < 3; ++k) Low[k] = std::min(Low[k], p[k]), High[k] = std::max(High[k], p[k]);
    }
    void Add(const Box &other) {
        for (int k = 0; k < 3; ++k) Low[k] = std::min(Low[k], other.Low[k]), High[k] = std::max(High[k], other.High[k]);
    }
    double Away(const float (&p)[3]) const {
        double sum = 0.0;
        for (int k = 0; k < 3; ++k) {
            const double off = std::max({static_cast<double>(Low[k]) - p[k], static_cast<double>(p[k]) - High[k], 0.0});
            sum += off * off;
        }
        return std::sqrt(sum);
    }
};

struct Batch {
    enum class Kind : uint8_t { Always, Near, Backing };   // backing: the flat triangles, darkened, behind what is near
    Kind Shown = Kind::Always;
    uint32_t Cell = 0U;
    SharedBytes Positions, Normals, Colours, Indices;   // f32 x3, s8 x3, u8 x4; 16 bits an index
    std::vector<std::array<float, 2>> St;
    uint32_t IndexCount = 0U;
    Box Bounds;
};
// What is seen together from nearby
struct Cell {
    Box Bounds;
    std::vector<uint32_t> Far;   // the flat triangles shown from further off
};
struct Model {
    std::vector<uint32_t> Replaced;   // the flat triangles never shown
    std::vector<Cell> Cells;
    std::vector<Batch> Batches;
    float Extent = 0.0F;              // the largest picture coordinate, either way
    size_t Triangles = 0U;
    double Milliseconds = 0.0;
    bool Empty() const { return Batches.empty(); }
};

namespace Detail {
constexpr size_t kMostBatches = 40U;   // for one draw of the game's
constexpr float kBackingShade = 0.5F;

struct Packer {
    std::vector<Batch> &Out;
    float &Extent;

    void Pack(const std::vector<Corner> &corners, Batch::Kind kind, uint32_t cell) const {
        constexpr size_t kMost = 65535U;
        struct Hash {
            size_t operator()(const std::array<uint32_t, 7> &key) const {
                uint64_t hash = 0xCBF29CE484222325ULL;
                for (const uint32_t value : key) hash = (hash ^ value) * 0x100000001B3ULL;
                return static_cast<size_t>(hash ^ (hash >> 29U));
            }
        };
        size_t at = 0U;
        while (at + 3U <= corners.size()) {
            std::unordered_map<std::array<uint32_t, 7>, uint16_t, Hash> known;
            std::vector<uint8_t> positions, normals, colours;
            std::vector<uint16_t> indices;
            Batch batch;
            batch.Shown = kind, batch.Cell = cell;
            for (; at + 3U <= corners.size() && known.size() + 3U <= kMost; at += 3U)
                for (size_t c = 0; c < 3U; ++c) {
                    const Corner &corner = corners[at + c];
                    std::array<uint32_t, 7> key{};
                    std::memcpy(key.data(), corner.Position, 12U);
                    std::memcpy(key.data() + 3, corner.Normal, 3U);
                    std::memcpy(key.data() + 4, corner.Colour, 4U);
                    std::memcpy(key.data() + 5, corner.St, 8U);
                    const auto [found, fresh] = known.emplace(key, static_cast<uint16_t>(known.size()));
                    if (fresh) {
                        const auto put = [](std::vector<uint8_t> &to, const void *from, size_t size) {
                            const auto *bytes = static_cast<const uint8_t *>(from);
                            to.insert(to.end(), bytes, bytes + size);
                        };
                        put(positions, corner.Position, 12U), put(normals, corner.Normal, 3U), put(colours, corner.Colour, 4U);
                        batch.St.push_back({corner.St[0], corner.St[1]});
                        batch.Bounds.Add(corner.Position);
                        Extent = std::max({Extent, std::abs(corner.St[0]), std::abs(corner.St[1])});
                    }
                    indices.push_back(found->second);
                }
            auto packed = std::make_shared<std::vector<uint8_t>>(indices.size() * 2U);
            std::memcpy(packed->data(), indices.data(), packed->size());
            batch.IndexCount = static_cast<uint32_t>(indices.size());
            batch.Positions = std::make_shared<const std::vector<uint8_t>>(std::move(positions));
            batch.Normals = std::make_shared<const std::vector<uint8_t>>(std::move(normals));
            batch.Colours = std::make_shared<const std::vector<uint8_t>>(std::move(colours));
            batch.Indices = std::move(packed);
            Out.push_back(std::move(batch));
        }
    }
};

// Each piece's place in the picture moved by whole repeats to lie about its start: far along a fence it is many repeats on
inline void Settle(std::vector<Corner> &corners, std::vector<size_t> parts) {
    parts.push_back(corners.size());
    if (parts.front() != 0U) parts.insert(parts.begin(), 0U);
    for (size_t p = 0; p + 1U < parts.size(); ++p)
        for (int k = 0; k < 2; ++k) {
            float low = 3.0e38F, high = -3.0e38F;
            for (size_t i = parts[p]; i < parts[p + 1U]; ++i) low = std::min(low, corners[i].St[k]), high = std::max(high, corners[i].St[k]);
            if (low > high) continue;
            const float by = std::round((low + high) * 0.5F);
            for (size_t i = parts[p]; i < parts[p + 1U]; ++i) corners[i].St[k] -= by;
        }
}
} // namespace Detail

// What was made of one draw's flat triangles, ready to draw. numbers: the draw's own of each of them; cell: how large a
// part of it is a batch of its own, in units
inline Model PackModel(std::vector<Result> &&made, const std::vector<Triangle> &flat, const std::vector<uint32_t> &numbers, double cell = 600.0) {
    Model model;
    std::vector<bool> gone(flat.size(), false);
    struct Gathered {
        std::vector<Corner> Solid, Near, Backing;
        std::vector<uint32_t> Far;
        Box Bounds;
    };
    std::vector<Group> groups;
    for (Result &result : made) {
        for (const size_t f : result.Replaced)
            if (!gone[f]) gone[f] = true, model.Replaced.push_back(numbers[f]);
        for (Group &group : result.Groups) {
            Detail::Settle(group.Solid, group.Parts), Detail::Settle(group.Fine, group.FineParts);
            groups.push_back(std::move(group));
        }
    }
    // Side by side in cells: as large as it takes for few enough batches
    std::map<std::array<int, 3>, Gathered> cells;
    for (double size = cell;; size *= 1.6) {
        cells.clear();
        std::vector<std::array<int, 3>> home;
        for (const Group &group : groups) {
            Box box;
            for (const auto *list : {&group.Solid, &group.Fine})
                for (const Corner &corner : *list) box.Add(corner.Position);
            std::array<int, 3> at{};
            for (size_t k = 0; k < 3U; ++k) at[k] = box.Low[0] > box.High[0] ? 0 : static_cast<int>(std::floor((box.Low[k] + box.High[k]) * 0.5 / size));
            home.push_back(at), cells[at];
        }
        if (cells.size() * 2U > Detail::kMostBatches / 2U && size < 1.0e5) continue;
        for (size_t g = 0; g < groups.size(); ++g) {
            Group &group = groups[g];
            Gathered &to = cells[home[g]];
            to.Solid.insert(to.Solid.end(), group.Solid.begin(), group.Solid.end());
            to.Near.insert(to.Near.end(), group.Fine.begin(), group.Fine.end());
            to.Backing.insert(to.Backing.end(), group.Backing.begin(), group.Backing.end());
            for (const Corner &corner : group.Fine) to.Bounds.Add(corner.Position);
            for (const size_t f : group.Far) {
                if (gone[f]) continue;
                gone[f] = true, to.Far.push_back(numbers[f]);
                for (Corner corner : flat[f]) {
                    to.Bounds.Add(corner.Position);
                    if (!group.Behind || !group.Backing.empty()) continue;
                    for (int k = 0; k < 3; ++k) corner.Colour[k] = static_cast<uint8_t>(std::lround(static_cast<float>(corner.Colour[k]) * Detail::kBackingShade));
                    to.Backing.push_back(corner);
                }
            }
            group = {};
        }
        break;
    }
    const Detail::Packer packer{model.Batches, model.Extent};
    for (auto &[at, part] : cells) {
        const auto number = static_cast<uint32_t>(model.Cells.size());
        model.Triangles += (part.Solid.size() + part.Near.size()) / 3U;
        packer.Pack(part.Solid, Batch::Kind::Always, number);
        std::vector<Corner>().swap(part.Solid);
        packer.Pack(part.Near, Batch::Kind::Near, number);
        std::vector<Corner>().swap(part.Near);
        packer.Pack(part.Backing, Batch::Kind::Backing, number);
        std::vector<Corner>().swap(part.Backing);
        model.Cells.push_back({part.Bounds, std::move(part.Far)});
    }
    return model;
}

// ---- A texture pack's own design ------------------------------------------------------------------
// A pack may paint a railing's scrolls or a fence's rails elsewhere than the game's picture, which their places are taken
// from: the model would wear paint that was made for another shape. Such a one is cut whole from the pack's own outline.
inline bool CanBeCut(const Recipe &how) { return (how.Make == Kind::Plate && how.Boards.empty()) || how.Make == Kind::Timbers || how.Make == Kind::Railing; }
inline Recipe CutAsPainted(const Recipe &how) {
    Recipe own = how;
    own.Make = Kind::Plate;
    own.Timbers.clear();
    float half = 0.55F;   // (wrought iron; timbers nearly as thick as the game's)
    for (const Timber &timber : how.Timbers)
        if (how.Make == Kind::Timbers) half = std::max(half, std::min((timber.Out - timber.In) * 0.4F, 2.2F));
    own.Plate[0] = std::max(how.Top, 0.0F), own.Plate[1] = std::min(how.Foot, 1.0F), own.Plate[2] = half;
    return own;
}
// A picture made smaller, each texel the mean of those it stands for; its alpha is kept as their mean
inline Picture Reduced(std::span<const uint8_t> rgba, uint32_t width, uint32_t height, uint32_t toWidth, uint32_t toHeight) {
    Picture made;
    if (toWidth == 0U || toHeight == 0U || width % toWidth != 0U || height % toHeight != 0U || rgba.size() < static_cast<size_t>(width) * height * 4U) return made;
    const uint32_t across = width / toWidth, down = height / toHeight;
    made.Width = static_cast<int>(toWidth), made.Height = static_cast<int>(toHeight);
    made.Rgba.resize(static_cast<size_t>(toWidth) * toHeight * 4U);
    for (uint32_t y = 0; y < toHeight; ++y)
        for (uint32_t x = 0; x < toWidth; ++x) {
            uint64_t sum[4]{};
            for (uint32_t v = 0; v < down; ++v)
                for (uint32_t u = 0; u < across; ++u) {
                    const uint8_t *texel = rgba.data() + (static_cast<size_t>(y * down + v) * width + x * across + u) * 4U;
                    for (size_t c = 0; c < 4U; ++c) sum[c] += texel[c];
                }
            for (size_t c = 0; c < 4U; ++c)
                made.Rgba[(static_cast<size_t>(y) * toWidth + x) * 4U + c] = static_cast<uint8_t>(sum[c] / (static_cast<uint64_t>(across) * down));
        }
    return made;
}
// How much of what either picture paints both do: 1 the same outline
inline double Alike(const Picture &one, const Picture &two) {
    if (!one.Valid() || !two.Valid() || one.Width != two.Width || one.Height != two.Height) return 1.0;
    size_t both = 0U, either = 0U;
    for (size_t i = 3U; i < static_cast<size_t>(one.Width) * static_cast<size_t>(one.Height) * 4U; i += 4U) {
        const bool a = one.Rgba[i] > 127U, b = two.Rgba[i] > 127U;
        both += a && b ? 1U : 0U, either += a || b ? 1U : 0U;
    }
    return either != 0U ? static_cast<double>(both) / static_cast<double>(either) : 1.0;
}
// Where a fence's rails and posts are painted, or a ladder's rungs and poles: the rows painted all along, the columns
// painted all the way between those, and where its paint starts
struct Bands {
    std::vector<std::array<double, 2>> Rails, Posts;
    double Top = 0.0;
};
inline Bands BandsOf(const Picture &picture) {
    Bands made;
    const auto painted = [&](int x, int y) { return picture.Texel(x, y)[3] > 127U; };
    const auto bands = [](const std::vector<bool> &full) {
        std::vector<std::array<double, 2>> out;
        const double size = static_cast<double>(full.size());
        for (size_t i = 0; i < full.size(); ++i) {
            if (!full[i]) continue;
            size_t to = i;
            while (to < full.size() && full[to]) ++to;
            if (static_cast<double>(to - i) >= 0.02 * size) out.push_back({static_cast<double>(i) / size, static_cast<double>(to) / size});
            i = to;
        }
        return out;
    };
    std::vector<bool> rows(static_cast<size_t>(picture.Height)), columns(static_cast<size_t>(picture.Width));
    int first = picture.Height;
    for (int y = 0; y < picture.Height; ++y) {
        int count = 0;
        for (int x = 0; x < picture.Width; ++x) count += painted(x, y) ? 1 : 0;
        if (count != 0) first = std::min(first, y);
        rows[static_cast<size_t>(y)] = count * 100 >= picture.Width * 92;
    }
    made.Rails = bands(rows), made.Top = static_cast<double>(first) / picture.Height;
    if (made.Rails.empty()) return made;
    const bool several = made.Rails.size() > 1U;
    const int from = static_cast<int>(made.Rails.front()[1] * picture.Height), to = several ? static_cast<int>(made.Rails.back()[0] * picture.Height) : picture.Height;
    for (int x = 0; x < picture.Width; ++x) {
        int count = 0, of = 0;
        for (int y = from; y < to; ++y) {
            if (rows[static_cast<size_t>(y)]) continue;
            ++of, count += painted(x, y) ? 1 : 0;
        }
        columns[static_cast<size_t>(x)] = of != 0 && count * 100 >= of * 88;
    }
    made.Posts = bands(columns);
    return made;
}
// The recipe with its timbers where another picture paints them, if that has as many of each
inline std::optional<Recipe> MovedTo(const Recipe &how, const Picture &game, const Picture &pack) {
    if (how.Make != Kind::Timbers && how.Make != Kind::Ladder && how.Make != Kind::TiedLadder) return std::nullopt;
    const Bands from = BandsOf(game), to = BandsOf(pack);
    if (from.Rails.empty() || from.Rails.size() != to.Rails.size() || from.Posts.empty() || from.Posts.size() != to.Posts.size()) return std::nullopt;
    using Places = std::vector<std::array<double, 2>>;   // from, to
    const auto places = [](const std::vector<std::array<double, 2>> &a, const std::vector<std::array<double, 2>> &b) {
        Places out{{0.0, 0.0}};
        for (size_t i = 0; i < a.size(); ++i)
            for (size_t side = 0; side < 2U; ++side) out.push_back({a[i][side], b[i][side]});
        out.push_back({1.0, 1.0});
        return out;
    };
    Places down = places(from.Rails, to.Rails), across = places(from.Posts, to.Posts);
    if (from.Top < from.Rails.front()[0] && to.Top < to.Rails.front()[0]) down.insert(down.begin() + 1, {from.Top, to.Top});
    const auto at = [](const Places &places, float value) {
        for (size_t i = 1; i < places.size(); ++i) {
            const auto &a = places[i - 1U], &b = places[i];
            if (value > b[0] || value < a[0] || b[0] - a[0] < 1.0e-6) continue;
            return static_cast<float>(a[1] + (value - a[0]) / (b[0] - a[0]) * (b[1] - a[1]));
        }
        return value;   // (past the picture's own edges)
    };
    Recipe own = how;
    for (Timber &timber : own.Timbers) {
        const Places &wide = timber.Rail ? down : across, &along = timber.Rail ? across : down;
        timber.Low = at(wide, timber.Low), timber.High = at(wide, timber.High);
        timber.From = at(along, timber.From), timber.To = at(along, timber.To);
        if (timber.High - timber.Low < 0.01F || timber.To - timber.From < 0.01F) return std::nullopt;
        if (timber.Turned[1] > timber.Turned[0]) timber.Turned[0] = at(along, timber.Turned[0]), timber.Turned[1] = at(along, timber.Turned[1]);
        if (timber.Plain[1] > timber.Plain[0]) {   // (kept well clear of what crosses it, which may be wider there)
            const float a = at(along, timber.Plain[0]), b = at(along, timber.Plain[1]);
            timber.Plain[0] = a + (b - a) * 0.2F, timber.Plain[1] = b - (b - a) * 0.2F;
        }
        if (timber.Butt > 0.0F) timber.Butt = at(along, timber.Butt);
    }
    return own;
}
// How much lighter than the bare wood both diagonals are at every crossing of a ladder's two poles and two rungs, as the
// rope of a tie is: the least of them, for the wood's own lightness
inline double PaintedTies(const Picture &picture, const Bands &bands) {
    if (bands.Rails.size() != 2U || bands.Posts.size() != 2U) return 0.0;
    const auto light = [&](double s, double t) {
        const uint8_t *texel = picture.Texel(static_cast<int>(std::floor(s * picture.Width)), static_cast<int>(std::floor(t * picture.Height)));
        return texel[3] > 127U ? 0.3 * texel[0] + 0.59 * texel[1] + 0.11 * texel[2] : 0.0;
    };
    const auto middle = [](const std::array<double, 2> &band) { return (band[0] + band[1]) * 0.5; };
    constexpr int kSteps = 12;
    double wood = 0.0;
    for (int i = 0; i < kSteps; ++i) {
        const double along = 0.3 + 0.4 * i / (kSteps - 1);
        for (const auto &rail : bands.Rails) wood += light(bands.Posts[0][1] + (bands.Posts[1][0] - bands.Posts[0][1]) * along, middle(rail)) / (kSteps * 4);
        for (const auto &post : bands.Posts) wood += light(middle(post), bands.Rails[0][1] + (bands.Rails[1][0] - bands.Rails[0][1]) * along) / (kSteps * 4);
    }
    double least = 1.0e6;
    for (const auto &rail : bands.Rails)
        for (const auto &post : bands.Posts)
            for (const double way : {1.0, -1.0}) {
                double rope = 0.0;
                for (int i = 0; i < kSteps; ++i) {   // (its two arms: a nail may shine in the middle)
                    const double off = (0.028 + 0.028 * (i / 2) / (kSteps / 2 - 1)) * (i % 2 != 0 ? 1.0 : -1.0);
                    rope += light(middle(post) + off, middle(rail) - off * way) / kSteps;
                }
                least = std::min(least, rope / std::max(wood, 1.0));
            }
    return least;
}
// A nailed ladder that the pack ties with rope: the game's own tied one, its timbers where the pack paints them
inline std::optional<Recipe> TiedAs(const Recipe &how, const Picture &pack) {
    if (how.Make != Kind::Ladder || how.Timbers.size() != 4U) return std::nullopt;
    const Bands bands = BandsOf(pack);
    if (PaintedTies(pack, bands) < 1.5) return std::nullopt;
    const auto &rails = bands.Rails, &posts = bands.Posts;
    Recipe own = how;
    own.Make = Kind::TiedLadder;
    own.Timbers.clear();
    const auto between = [](double a, double b) { return std::array<float, 2>{static_cast<float>(a + (b - a) * 0.28), static_cast<float>(b - (b - a) * 0.28)}; };
    const auto up = between(rails[0][1], rails[1][0]), along = between(posts[0][1], posts[1][0]);
    for (const auto &post : posts)
        own.Timbers.push_back({.Low = static_cast<float>(post[0]), .High = static_cast<float>(post[1]), .In = -4.2F, .Out = 0.2F, .Bevel = 0.9F, .Plain = {up[0], up[1]}});
    for (const auto &rail : rails)
        own.Timbers.push_back({.Rail = true, .Low = static_cast<float>(rail[0]), .High = static_cast<float>(rail[1]), .In = -1.4F, .Out = 1.6F, .Bevel = 0.55F, .Plain = {along[0], along[1]}});
    return own;
}
// How far down a picture each wire is wound round the posts: where it shows just past both of a post's edges
inline std::vector<float> WoundAt(const Picture &picture) {
    std::vector<float> places;
    const auto shows = [&](int x, int y) { return picture.Texel(x, y)[3] > 127U; };
    int left = picture.Width / 2, right = left;   // (the bare post, near its foot)
    const int foot = picture.Height * 9 / 10;
    if (!shows(left, foot)) return places;
    while (left > 0 && shows(left - 1, foot)) --left;
    while (right + 1 < picture.Width && shows(right + 1, foot)) ++right;
    const int past = std::max(1, picture.Width / 100), least = std::max(2, picture.Height / 64);
    for (int y = 0, from = -1; y <= picture.Height; ++y) {
        const bool wound = y < picture.Height && (shows(left - past, y) && shows(right + past, y));
        if (wound && from < 0) from = y;
        if (wound || from < 0) continue;
        if (y - from >= least) places.push_back(static_cast<float>(from + y) * 0.5F / static_cast<float>(picture.Height));
        from = -1;
    }
    return places;
}
// A recipe for a pack's picture, to be made from that; none: the game's holds
struct ForPack {
    std::optional<Recipe> How;
    bool Cut = false;   // (whole, from its outline)
};
inline ForPack RecipeFor(const Recipe &how, const Picture &game, const Picture &pack) {
    if (!game.Valid() || !pack.Valid()) return {};
    if (!how.Wires.empty()) {
        Recipe own = how;
        own.Wires = WoundAt(pack);
        if (own.Wires.size() == how.Wires.size()) return {std::move(own), false};
        return {};
    }
    if (auto tied = TiedAs(how, pack)) return {std::move(tied), false};
    const double alike = Alike(game, Reduced(pack.Rgba, static_cast<uint32_t>(pack.Width), static_cast<uint32_t>(pack.Height), static_cast<uint32_t>(game.Width), static_cast<uint32_t>(game.Height)));
    if (alike < 0.8)
        if (auto moved = MovedTo(how, game, pack)) return {std::move(moved), false};
    if (alike < (how.Make == Kind::Plate ? 0.8 : 0.6) && CanBeCut(how)) return {CutAsPainted(how), true};
    return {};
}
// A pack's picture as small as its outline can still be read from
inline Picture PackOutline(const Picture &game, std::span<const uint8_t> rgba, uint32_t width, uint32_t height) {
    if (!game.Valid()) return {};
    uint32_t w = width, h = height;
    while (std::max(w, h) > 256U && w % 2U == 0U && h % 2U == 0U) w /= 2U, h /= 2U;
    return Reduced(rgba, width, height, w, h);
}

// Everything known of one picture
struct Known {
    std::vector<const Recipe *> Recipes;
    const Plant *Grows = nullptr;
    bool Caps = false;
    bool Any() const { return !Recipes.empty() || Grows != nullptr || Caps; }
    bool Placed() const { return std::any_of(Recipes.begin(), Recipes.end(), [](const Recipe *recipe) { return recipe->Placed; }); }
};
inline const Known *Find(uint64_t texture) {
    static const std::unordered_map<uint64_t, Known> &all = *new std::unordered_map<uint64_t, Known>([] {
        std::unordered_map<uint64_t, Known> list;
        for (const Recipe &recipe : Recipes()) {
            list[recipe.Texture].Recipes.push_back(&recipe);
        }
        for (const Plant &plant : Plants())
            if (list[plant.Texture].Grows == nullptr) list[plant.Texture].Grows = &plant;
        for (const uint64_t cap : {0x6EFF58BEC75180B3ULL, 0x64F3AD73588AFED4ULL})
            if (CapsAFence(cap)) list[cap].Caps = true;
        return list;
    }());
    const auto found = all.find(texture);
    return found == all.end() ? nullptr : &found->second;
}

// One thread for the building, as the scenery comes up; the flat one is shown until its model is there
struct Builder {
    std::mutex Lock;
    std::condition_variable Come;
    std::deque<std::function<void()>> Jobs;
    std::thread Thread;
    std::atomic<bool> Stopped{false};
};
inline Builder &TheBuilder() {
    static Builder &builder = *new Builder;
    return builder;
}
inline bool BuildingStopped() { return TheBuilder().Stopped.load(std::memory_order_relaxed); }

inline void BuildLater(std::function<void()> job) {
    Builder &builder = TheBuilder();
    {
        const std::lock_guard guard(builder.Lock);
        if (BuildingStopped()) return;
        builder.Jobs.push_back(std::move(job));
        if (!builder.Thread.joinable())
            builder.Thread = std::thread([&builder] {
#if defined(__ANDROID__)
                // Below the game's, the renderer's and the headset's threads: a standalone headset has no core to spare
                setpriority(PRIO_PROCESS, 0, 10);   // the calling thread
#endif
                for (;;) {
                    std::function<void()> next;
                    {
                        std::unique_lock guard(builder.Lock);
                        builder.Come.wait(guard, [&builder] { return builder.Stopped || !builder.Jobs.empty(); });
                        if (builder.Stopped) return;
                        next = std::move(builder.Jobs.front());
                        builder.Jobs.pop_front();
                    }
                    // (one that cannot be made, short of memory: its scenery stays flat)
                    try {
                        next();
                    } catch (const std::exception &error) {
                        std::fprintf(stderr, "TRIAEVUM_VR 3D models: one could not be made (%s)\n", error.what());
                    }
                }
            });
    }
    builder.Come.notify_one();
}

// The thread ended, what still waits dropped: before the end of the program destroys what the building reads
inline void StopBuilding() {
    Builder &builder = TheBuilder();
    std::deque<std::function<void()>> dropped;
    {
        const std::lock_guard guard(builder.Lock);
        builder.Stopped = true;
        dropped.swap(builder.Jobs);
    }
    builder.Come.notify_all();
    if (builder.Thread.joinable()) builder.Thread.join();
}

} // namespace Oot3dVrSolid
