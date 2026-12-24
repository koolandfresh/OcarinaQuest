#pragma once
// Scenery the game draws as see-through cards - fences, ladders, railings, bars, wire - made solid: timbers and
// bars with thickness, cut from the cards' own picture and shaded from their own vertex colours. It works on
// triangles and a decoded picture alone: it needs no file and holds nothing of the game's.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <numbers>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Oot3dVrSolid {

struct Corner {
    float Position[3];
    int8_t Normal[3];
    uint8_t Colour[4];
    float St[2];   // the picture's own coordinates: 0 to 1 is one repeat, t down from its top
};
using Triangle = std::array<Corner, 3>;

// One texture, decoded: 4 bytes a texel, its top row first
struct Picture {
    int Width = 0, Height = 0;
    std::vector<uint8_t> Rgba;
    bool Valid() const { return Width > 0 && Height > 0 && Rgba.size() >= static_cast<size_t>(Width) * static_cast<size_t>(Height) * 4U; }
    const uint8_t *Texel(int x, int y) const {   // repeated past its edges
        x %= Width, y %= Height;
        if (x < 0) x += Width;
        if (y < 0) y += Height;
        return Rgba.data() + (static_cast<size_t>(y) * static_cast<size_t>(Width) + static_cast<size_t>(x)) * 4U;
    }
};

// A run of scenery: what is always drawn, what only from nearby (rope, wire), and the flat triangles that take the
// place of the latter from farther off
struct Group {
    std::vector<Corner> Solid, Fine;
    std::vector<size_t> Parts, FineParts;   // where each piece of Solid and of Fine starts
    std::vector<size_t> Far;
    bool Behind = false;   // the flat triangles are seen from nearby too, darkened, behind what is solid
    std::vector<Corner> Backing;   // or these in their place
};
struct Result {
    std::vector<Group> Groups;
    std::vector<size_t> Replaced;   // the given triangles the solid ones stand in for at any distance
    size_t Triangles() const {
        size_t count = 0U;
        for (const auto &group : Groups) count += (group.Solid.size() + group.Fine.size()) / 3U;
        return count;
    }
};

// ---- What each picture holds --------------------------------------------------------------------
// A timber or bar, in the picture's coordinates for one repeat; its depth in the game's units
struct Timber {
    bool Rail = false;               // along the picture's s, else down its t
    float Low = 0.0F, High = 0.0F;   // its edges
    float In = -2.0F, Out = 2.0F;    // its back and front
    float From = 0.0F, To = 1.0F;    // its ends; 0 and 1: it runs on into the next repeat
    float Bevel = 0.6F;
    bool Round = false;
    float Tip = 0.0F;                // this much of its start narrows to a point
    float Butt = -1.0F;              // cut into boards here in every repeat
    bool Flush = false;              // set against the next one: its edges are painted as they are
    float Plain[2] = {0.0F, 0.0F};   // drawn to and fro with this stretch of the picture: where nothing crosses it
    std::vector<std::array<float, 3>> Head;   // the shape of its start: how far along, how wide and how deep for its size
    // A turned one: as wide as it is painted from Turned[0] to Turned[1] along it, looking no further than Turned[2] to
    // either side of its middle. With no depth of its own it is as deep as it is wide.
    float Turned[3] = {0.0F, 0.0F, 0.0F};
    bool Ragged = false;  // its start is broken off as it is painted
};
enum class Kind : uint8_t { Timbers, Ladder, TiedLadder, Railing, Wire, Plate };
struct Recipe {
    uint64_t Texture = 0U;
    Kind Make = Kind::Timbers;
    std::vector<Timber> Timbers;
    float Top = -1.0e6F, Foot = 1.0e6F;   // the part of the picture this is about, where it holds other things too
    float LeastAcross = 0.2F, LeastDown = 0.1F;   // of a repeat: a smaller card is no more than an edge
    float Shade[3] = {1.35F, 0.75F, 0.5F};        // of what faces up, along and down
    float Lean = 0.0F;                            // how far boards sit off their line
    bool Alone = false;                           // the rest of the same picture beside it is solid already
    float Plate[3] = {0.0F, 1.0F, 0.7F};          // a plate's top and foot in the picture, and half its thickness
    std::vector<std::array<float, 2>> Boards;     // broken boards along it, cut out as they are painted: the top and foot of each; the plate runs on behind them
    float Upright[2] = {0.0F, 0.0F};              // what is painted from here to here, across them, is the plate's own
    std::vector<float> Wires;                     // barbed wire: how far down the picture each is wound round its posts; none: the three of Hyrule Field's own
    bool Placed = false;                          // not part of a room: an object that stands in it
};
inline const std::vector<Recipe> &Recipes() {
    static const std::vector<Recipe> &recipes = *new std::vector<Recipe>([] {
        std::vector<Recipe> list;
        const auto rail = [](float low, float high, float half, float butt = 0.5F) {
            return Timber{.Rail = true, .Low = low, .High = high, .In = -half, .Out = half, .Bevel = 0.75F, .Butt = butt};
        };
        const auto post = [](float low, float high, float half, float from, float to) {
            return Timber{.Low = low, .High = high, .In = -half, .Out = half, .From = from, .To = to, .Bevel = 0.8F};
        };
        const auto fence = [&](uint64_t texture, std::vector<Timber> timbers, float foot = 1.0e6F, float lean = 0.28F) {
            list.push_back({.Texture = texture, .Timbers = std::move(timbers), .Foot = foot, .LeastDown = 0.35F * std::min(foot, 1.0F), .Lean = lean});
        };
        // Post and two rails: Hyrule Field, the guard's hut, Kokiri Forest, its houses, the Market
        const std::vector<Timber> plain{post(0.40F, 0.60F, 2.7F, 0.03F, 0.52F), rail(0.0015F, 0.108F, 3.8F), rail(0.227F, 0.313F, 3.8F)};
        fence(0x74CCDC6A5C01A3F8ULL, plain, 0.505F);
        fence(0xE0670D07D7C55351ULL, plain, 0.505F);
        fence(0x413D442F5FDB8661ULL, {post(0.41F, 0.605F, 2.7F, 0.03F, 0.50F), rail(0.0015F, 0.10F, 3.8F), rail(0.236F, 0.334F, 3.8F)}, 0.505F);
        fence(0x9E95FF00ADF7956EULL, {post(0.41F, 0.605F, 2.0F, 0.06F, 1.0F), rail(0.003F, 0.20F, 2.8F), rail(0.472F, 0.67F, 2.8F)});
        fence(0x4F650177C60DCBCAULL, {post(0.41F, 0.59F, 1.4F, 0.06F, 1.0F), rail(0.003F, 0.185F, 2.0F), rail(0.472F, 0.655F, 2.0F)});
        fence(0xB3F91E006E757895ULL, {post(0.395F, 0.605F, 1.5F, 0.10F, 1.0F), rail(0.08F, 0.217F, 2.2F, -1.0F), rail(0.533F, 0.67F, 2.2F, -1.0F)});
        for (const uint64_t texture : {0x4445E994778FFB9FULL, 0x8F5E1CC80E4BDE5CULL})   // the Market's entrance, whole and in ruins
            fence(texture, {post(0.315F, 0.685F, 4.2F, 0.035F, 1.0F), rail(0.142F, 0.357F, 5.2F, -1.0F), rail(0.518F, 0.732F, 5.2F, -1.0F)});
        // Pickets on two rails: the Temple of Time's, the Gerudos'
        const auto picket = [](float low, float high, float from, float to, float half, float tip) {
            return Timber{.Low = low, .High = high, .In = -half, .Out = half, .From = from, .To = to, .Bevel = 0.5F, .Tip = tip};
        };
        fence(0xFD48481D2ABCAB20ULL, {picket(0.065F, 0.25F, 0.065F, 1.0F, 1.1F, 0.15F), picket(0.41F, 0.59F, 0.065F, 1.0F, 1.1F, 0.15F),
                              picket(0.752F, 0.94F, 0.065F, 1.0F, 1.1F, 0.15F), rail(0.22F, 0.372F, 1.9F, -1.0F), rail(0.66F, 0.81F, 1.9F, -1.0F)});
        // ... the same in ruins: one hangs from its rail, one has snapped, the rails end short of each other
        list.push_back({.Texture = 0x3A80B879A9A62006ULL, .Make = Kind::Plate, .LeastDown = 0.35F, .Plate = {0.0F, 1.0F, 1.1F},
                        .Boards = {{14.0F / 64.0F, 24.0F / 64.0F}, {42.0F / 64.0F, 52.0F / 64.0F}}, .Upright = {65.0F / 128.0F, 85.5F / 128.0F}});
        fence(0x0E0D25B843DBB1CFULL, {picket(0.095F, 0.235F, 0.035F, 0.95F, 1.8F, 0.13F), picket(0.44F, 0.578F, 0.035F, 0.95F, 1.8F, 0.13F),
                              picket(0.767F, 0.905F, 0.035F, 0.95F, 1.8F, 0.13F), rail(0.425F, 0.59F, 2.7F, -1.0F), rail(0.863F, 0.998F, 2.7F, -1.0F)});
        // A black post with two boards and one at the foot (Hyrule Castle's drawbridge); its spear is a picture of its own
        fence(0xF58B5FD67339D8C1ULL, {post(0.33F, 0.67F, 2.6F, 0.245F, 1.0F), rail(0.292F, 0.382F, 3.4F, -1.0F), rail(0.58F, 0.67F, 3.4F, -1.0F),
                              rail(0.885F, 0.998F, 3.4F, -1.0F),
                              Timber{.Low = 0.33F, .High = 0.67F, .In = -2.6F, .Out = 2.6F, .From = 0.004F, .To = 0.30F, .Bevel = 0.3F,
                                     .Head = {{0.0F, 0.05F, 0.12F}, {0.04F, 0.41F, 0.3F}, {0.07F, 0.82F, 0.42F}, {0.115F, 1.55F, 0.5F}, {0.155F, 1.95F, 0.5F},
                                              {0.183F, 2.13F, 0.42F}, {0.2F, 1.22F, 0.6F}, {0.235F, 1.0F, 0.8F}}}});
        // Lashed lattices: Kakariko's
        fence(0x770D67874F7C15DDULL, {Timber{.Low = 0.41F, .High = 0.594F, .In = -2.0F, .Out = 1.2F, .Bevel = 0.6F},
                              Timber{.Rail = true, .Low = 0.41F, .High = 0.594F, .In = -0.6F, .Out = 2.6F, .Bevel = 0.6F}});
        {
            const auto pole = [](float low, float high) { return Timber{.Low = low, .High = high, .In = -1.9F, .Out = 0.9F, .From = 0.025F, .To = 0.748F, .Bevel = 0.5F}; };
            const auto cross = [](float low, float high) { return Timber{.Rail = true, .Low = low, .High = high, .In = -0.7F, .Out = 2.0F, .From = 0.015F, .To = 0.95F, .Bevel = 0.5F}; };
            fence(0x1F32B0274FBE0496ULL, {pole(0.113F, 0.188F), pole(0.405F, 0.478F), pole(0.69F, 0.764F), cross(0.102F, 0.148F), cross(0.258F, 0.302F),
                                  cross(0.431F, 0.473F), cross(0.60F, 0.644F)}, 0.76F);
        }
        // Planks side by side: the Graveyard's, the ruined Market's
        const auto plank = [](float low, float high, float top, float half, bool ragged = true, float back = 0.0F) {
            return Timber{.Low = low, .High = high, .In = -half - back, .Out = half - back, .From = top, .To = 1.0F, .Bevel = 0.45F, .Flush = true, .Ragged = ragged};
        };
        // (its boards behind the flat fence's face: the posters on it hang just before that)
        fence(0x33D702D6973D542AULL, {plank(0.0F, 0.34375F, 0.004F, 1.3F, true, 1.0F), plank(0.34375F, 0.671875F, 0.004F, 1.3F, true, 1.0F), plank(0.671875F, 1.0F, 0.004F, 1.3F, true, 1.0F)});
        fence(0x7DC1D3003461B5ACULL, {plank(0.02F, 0.225F, 0.01F, 1.4F), plank(0.27F, 0.48F, 0.01F, 1.4F), plank(0.52F, 0.735F, 0.01F, 1.4F),
                                  plank(0.78F, 0.985F, 0.01F, 1.4F), rail(0.85F, 0.998F, 2.2F, -1.0F),
                                  plank(-0.03F, 0.035F, 0.172F, 0.6F, false), plank(0.21F, 0.28F, 0.27F, 0.6F, false), plank(0.47F, 0.525F, 0.36F, 0.6F, false), plank(0.72F, 0.795F, 0.24F, 0.6F, false)});
        // The potion shop's lattice, the courtyard's window
        {
            std::vector<Timber> lattice;
            for (int k = 0; k < 4; ++k) {
                const float at = 0.125F + 0.25F * static_cast<float>(k);
                lattice.push_back({.Low = at, .High = at + 0.125F, .In = -0.3F, .Out = 1.0F, .Bevel = 0.25F});
                lattice.push_back({.Rail = true, .Low = at, .High = at + 0.125F, .In = -1.0F, .Out = 0.5F, .Bevel = 0.25F});
            }
            fence(0x8CD954F87093C4CFULL, std::move(lattice));
        }
        fence(0x4CE681130B24AF9AULL, {Timber{.Low = 0.469F, .High = 0.531F, .In = -1.4F, .Out = 1.4F, .Bevel = 0.4F},
                              Timber{.Rail = true, .Low = 0.469F, .High = 0.531F, .In = -1.4F, .Out = 1.4F, .Bevel = 0.4F}}, 1.0e6F, 0.0F);

        // Bars: the Forest and Fire Temples', the wells' and Hyrule Field's
        const auto rod = [](float low, float high, float from = 0.0F, float to = 1.0F) {
            return Timber{.Low = low, .High = high, .In = -1.6F, .Out = 1.6F, .From = from, .To = to, .Round = true};
        };
        const auto bars = [&](uint64_t texture, std::vector<Timber> timbers) {
            list.push_back({.Texture = texture, .Timbers = std::move(timbers), .LeastAcross = 0.4F, .LeastDown = 0.015F, .Shade = {1.4F, 0.8F, 0.55F}});
        };
        bars(0x937360945BACBC73ULL, {rod(0.08F, 0.158F, 0.05F), rod(0.345F, 0.42F, 0.05F), rod(0.58F, 0.657F, 0.05F), rod(0.845F, 0.92F, 0.05F),
                            Timber{.Rail = true, .Low = 0.002F, .High = 0.155F, .In = -2.4F, .Out = 2.4F, .Bevel = 0.5F}});
        for (const uint64_t texture : {0x17585F262A7C3989ULL, 0xC6651173BD362F8FULL})
            bars(texture, {Timber{.Low = 0.125F, .High = 0.375F, .In = -1.5F, .Out = 1.5F, .Bevel = 0.6F},
                           Timber{.Low = 0.625F, .High = 0.875F, .In = -1.5F, .Out = 1.5F, .Bevel = 0.6F}});
        bars(0xB402D6D190EAD4DFULL, {rod(0.08F, 0.155F), rod(0.283F, 0.358F), rod(0.486F, 0.56F), rod(0.69F, 0.764F), rod(0.877F, 0.952F)});
        bars(0x79ABA2364AFF4B89ULL, {rod(0.126F, 0.374F), rod(0.626F, 0.874F)});
        {
            std::vector<Timber> grille;
            for (int k = 0; k < 8; ++k) grille.push_back(rod(0.0395F + 0.125F * static_cast<float>(k), 0.086F + 0.125F * static_cast<float>(k)));
            for (const float at : {0.408F, 0.908F})
                grille.push_back({.Rail = true, .Low = at, .High = at + 0.09F, .In = -2.4F, .Out = 2.4F, .Bevel = 0.5F});
            bars(0x44670A9CED1DB755ULL, std::move(grille));
        }

        // Ladders. Lashed: poles behind, rungs in front, a rope tie at each joint
        const auto ladder = [&](uint64_t texture, Kind kind, std::vector<Timber> timbers) {
            list.push_back({.Texture = texture, .Make = kind, .Timbers = std::move(timbers), .LeastAcross = 0.8F, .LeastDown = 0.2F, .Shade = {1.35F, 0.72F, 0.55F}});
        };
        const auto lashed = [&](uint64_t texture, float left, float right, float wide, float first, float high, float from, float to) {
            const auto pole = [&](float low) {
                return Timber{.Low = low, .High = low + wide, .In = -4.2F, .Out = 0.2F, .Bevel = 0.9F, .Plain = {from, to}};
            };
            const auto rung = [&](float low) {
                return Timber{.Rail = true, .Low = low, .High = low + high, .In = -1.4F, .Out = 1.6F, .Bevel = 0.55F, .Plain = {0.24F, 0.76F}};
            };
            ladder(texture, Kind::TiedLadder, {pole(left), pole(right), rung(first), rung(first + 0.515F)});
        };
        for (const uint64_t texture : {0x9135F18E5409679AULL, 0x9F3ED4AE4A38F067ULL, 0xCE0AEFAB51E3CC29ULL, 0xB9704E1A0F09F468ULL, 0x324EE9258D923B9BULL, 0x5E842AFA431E9729ULL})
            lashed(texture, 0.05F, 0.815F, 0.135F, 0.175F, 0.166F, 0.37F, 0.66F);
        lashed(0xD9BC5B291E896198ULL, 0.112F, 0.72F, 0.168F, 0.175F, 0.166F, 0.37F, 0.66F);
        lashed(0x6B788DC6EE7E26F8ULL, 0.033F, 0.798F, 0.169F, 0.018F, 0.198F, 0.25F, 0.48F);
        // ... nailed boards
        const auto side = [](float low, float high) { return Timber{.Low = low, .High = high, .In = -3.4F, .Out = 0.0F, .Bevel = 0.6F}; };
        const auto step = [](float low, float high) { return Timber{.Rail = true, .Low = low, .High = high, .In = -0.4F, .Out = 1.5F, .Bevel = 0.4F}; };
        ladder(0xDBE867AC67C094F3ULL, Kind::Ladder, {side(0.063F, 0.28F), side(0.72F, 0.937F), step(-0.03F, 0.245F)});
        ladder(0xD9D7BDADC0E06ED5ULL, Kind::Ladder, {side(0.047F, 0.187F), side(0.813F, 0.953F), step(0.157F, 0.297F), step(0.673F, 0.812F)});
        ladder(0x03E8057E1F3324D9ULL, Kind::Ladder, {side(0.032F, 0.202F), side(0.798F, 0.968F), step(0.157F, 0.36F), step(0.673F, 0.875F)});
        // ... iron: round rungs between two flat sides
        const auto iron = [](float low, float high) { return Timber{.Low = low, .High = high, .In = -3.0F, .Out = 0.6F, .Bevel = 0.5F}; };
        const auto rung = [](float low, float high, float from, float to) {
            return Timber{.Rail = true, .Low = low, .High = high, .In = -2.3F, .Out = 0.3F, .From = from, .To = to, .Round = true};
        };
        for (const uint64_t texture : {0x8D98211184A3C1A9ULL})
            ladder(texture, Kind::Ladder, {iron(0.0F, 0.156F), iron(0.844F, 1.0F), rung(0.188F, 0.36F, 0.12F, 0.88F), rung(0.703F, 0.86F, 0.12F, 0.88F)});
        for (const uint64_t texture : {0xA4237813E2B4AEEBULL, 0x928F75251421ADD5ULL})
            ladder(texture, Kind::Ladder, {iron(0.0F, 0.156F), iron(0.844F, 1.0F), rung(0.0F, 0.141F, 0.12F, 0.88F), rung(0.5F, 0.641F, 0.12F, 0.88F)});
        // ... and rungs alone, set in the wall on brackets
        const auto staple = [](float low, float high, float from, float to) {
            return Timber{.Rail = true, .Low = low, .High = high, .In = -1.6F, .Out = 1.6F, .From = from, .To = to, .Round = true};
        };
        const auto bracket = [](float low, float high, float from, float to) {
            return Timber{.Low = low, .High = high, .In = -9.0F, .Out = 1.2F, .From = from, .To = to, .Bevel = 0.3F};
        };
        {
            std::vector<Timber> rungs;
            for (int k = 0; k < 4; ++k) {
                const float at = 0.25F * static_cast<float>(k);
                rungs.push_back(staple(at + 0.002F, at + 0.108F, 0.0F, 1.0F));
                for (const float s : {0.062F, 0.89F}) rungs.push_back(bracket(s, s + 0.047F, at + 0.03F, at + 0.14F));
            }
            ladder(0xDC394AF9595CEB96ULL, Kind::Ladder, std::move(rungs));
        }
        ladder(0x9B3D80CA7B4FB485ULL, Kind::Ladder, {staple(0.32F, 0.74F, 0.004F, 0.97F), bracket(0.095F, 0.155F, 0.45F, 0.99F), bracket(0.845F, 0.905F, 0.45F, 0.99F)});
        for (const uint64_t texture : {0x17C51A2F0C28C45FULL, 0x28575B6B555D429CULL}) {   // (their sides are boxes already)
            ladder(texture, Kind::Ladder, {staple(0.02F, 0.155F, 0.205F, 0.985F), staple(0.52F, 0.655F, 0.205F, 0.985F)});
            list.back().LeastAcross = 0.6F, list.back().Alone = true;
        }

        // Ironwork turned from its places in the picture, and what is traced from it
        {   // the Temple of Time's railing
            for (const uint64_t texture : {0xA5A4C5196729EAE1ULL, 0x57FAA70433FEE4A4ULL})   // whole, and rusted in the ruins
                list.push_back({.Texture = texture, .Make = Kind::Railing, .LeastAcross = 0.4F, .LeastDown = 0.8F, .Shade = {1.5F, 0.85F, 0.55F}});
        }
        const auto turned = [](float low, float high, float from, float to, float turnedFrom, float turnedTo, float reach) {
            return Timber{.Low = low, .High = high, .In = 0.0F, .Out = 0.0F, .From = from, .To = to, .Round = true, .Turned = {turnedFrom, turnedTo, reach}};
        };
        const auto along = [](Timber timber) {
            timber.Rail = true;
            return timber;
        };
        const auto ironwork = [&](uint64_t texture, Kind kind, std::vector<Timber> timbers) {
            list.push_back({.Texture = texture, .Make = kind, .Timbers = std::move(timbers), .LeastAcross = 0.1F, .LeastDown = 0.1F, .Shade = {1.4F, 0.85F, 0.6F}});
        };
        constexpr float a = 1.0F / 128.0F, b = 1.0F / 64.0F, c = 1.0F / 32.0F;
        // The castle courtyard's: spears and thin posts, rails between the scrolls
        ironwork(0x4C38CC3908039D02ULL, Kind::Plate,
                 {turned(30.2F * a, 35.0F * a, 9.0F * a, 1.0F, 9.0F * a, 33.5F * a, 9.0F * a), turned(94.2F * a, 99.0F * a, 9.0F * a, 1.0F, 9.0F * a, 33.5F * a, 9.0F * a),
                  turned(62.2F * a, 66.0F * a, 28.0F * a, 1.0F, 28.0F * a, 40.0F * a, 5.0F * a), turned(-1.8F * a, 2.0F * a, 28.0F * a, 1.0F, 28.0F * a, 40.0F * a, 5.0F * a),
                  along(turned(41.0F * a, 47.0F * a, 49.2F * a, 79.8F * a, 0.0F, 0.0F, 0.0F)), along(turned(41.0F * a, 47.0F * a, 113.2F * a, 143.8F * a, 0.0F, 0.0F, 0.0F)),
                  along(turned(101.0F * a, 107.0F * a, 49.2F * a, 78.8F * a, 0.0F, 0.0F, 0.0F)), along(turned(101.0F * a, 107.0F * a, 113.2F * a, 142.8F * a, 0.0F, 0.0F, 0.0F))});
        list.back().Plate[2] = 1.3F;
        // Hyrule Castle's gate: spears on two rails, posts below them, a base
        const auto held = [](float low, float high, float from) {   // (a little wider and deeper than the plate it holds)
            return Timber{.Low = (low - 0.15F) * b, .High = (high + 0.15F) * b, .In = -1.35F, .Out = 1.35F, .From = from * a, .To = 124.0F * a, .Bevel = 0.45F};
        };
        ironwork(0x51DA67121CE16176ULL, Kind::Plate,
                 {turned(31.0F * b, 34.0F * b, 11.0F * a, 34.0F * a, 11.0F * a, 31.0F * a, 6.0F * b), turned(-1.0F * b, 2.0F * b, 11.0F * a, 34.0F * a, 11.0F * a, 31.0F * a, 6.0F * b),
                  held(-1.0F, 2.0F, 34.0F), held(15.0F, 17.0F, 54.0F),
                  held(48.0F, 50.0F, 54.0F),
                  Timber{.Rail = true, .Low = 31.0F * a, .High = 37.0F * a, .In = -2.6F, .Out = 2.6F, .Bevel = 0.8F},
                  Timber{.Rail = true, .Low = 52.0F * a, .High = 57.0F * a, .In = -2.6F, .Out = 2.6F, .Bevel = 0.8F},
                  Timber{.Rail = true, .Low = 122.0F * a, .High = 1.0F, .In = -3.4F, .Out = 3.4F, .Bevel = 0.8F}});
        list.back().Plate[0] = 34.0F * a, list.back().Plate[1] = 125.0F * a;
        // Ganon's organ, his tower's spears, his hall's; the Spirit Temple's spikes, a balcony's posts, spears by the drawbridge
        ironwork(0xB50FB153A58FDA99ULL, Kind::Plate, {Timber{.Rail = true, .Low = 49.8F * a, .High = 55.6F * a, .In = -0.9F, .Out = 0.9F, .Bevel = 0.3F}});
        list.back().Plate[2] = 0.5F;
        const std::vector<Timber> spears{turned(13.5F * b, 20.5F * b, 0.0F, 48.0F * b, 0.0F, 48.0F * b, 7.6F * b), turned(45.5F * b, 52.5F * b, 0.0F, 48.0F * b, 0.0F, 48.0F * b, 7.6F * b),
                                         along(turned(32.0F * b, 35.2F * b, 0.0F, 1.0F, 0.0F, 1.0F, 3.2F * b)), along(turned(41.0F * b, 45.0F * b, 0.0F, 1.0F, 0.0F, 1.0F, 3.4F * b)),
                                         along(turned(53.5F * b, 57.5F * b, 0.0F, 1.0F, 0.0F, 1.0F, 3.0F * b)),
                                         turned(14.5F * b, 19.5F * b, 49.0F * b, 58.0F * b, 49.0F * b, 54.0F * b, 3.2F * b), turned(46.5F * b, 51.5F * b, 49.0F * b, 58.0F * b, 49.0F * b, 54.0F * b, 3.2F * b),
                                         Timber{.Rail = true, .Low = 57.0F * b, .High = 1.0F, .In = -5.0F, .Out = 5.0F, .Bevel = 0.8F}};
        ironwork(0x3FA0896D51AB5969ULL, Kind::Timbers, spears);
        ironwork(0xF606B130AE5294D3ULL, Kind::Timbers, spears);
        ironwork(0x099F3C12CCDF4973ULL, Kind::Timbers, {turned(12.5F * c, 20.5F * c, 14.0F * b, 62.0F * b, 14.0F * b, 62.0F * b, 7.6F * c)});
        ironwork(0xB300CF74CFDFC868ULL, Kind::Timbers, {along(turned(43.5F * b, 47.5F * b, 0.0F, 1.0F, 0.0F, 1.0F, 4.5F * b)), along(turned(53.8F * b, 57.8F * b, 0.0F, 1.0F, 0.0F, 1.0F, 4.5F * b))});
        {
            std::vector<Timber> spikes;
            for (const float at : {8.5F, 24.5F, 40.5F, 56.5F}) {
                spikes.push_back(turned((at - 4.6F) * b, (at + 4.6F) * b, 0.5F * c, 27.0F * c, 0.0F, 0.0F, 0.0F));
                spikes.back().Head = {{0.0F, 0.06F, 0.06F}, {8.0F * c, 0.5F, 0.5F}, {19.0F * c, 1.1F, 1.1F}, {25.0F * c, 0.86F, 0.86F}};
            }
            spikes.push_back({.Rail = true, .Low = 26.0F * c, .High = 1.0F, .In = -5.2F, .Out = 5.2F, .Bevel = 0.7F});
            for (const uint64_t texture : {0x0CA8A0D562A5968CULL, 0x700F50D8CD9F03F3ULL}) ironwork(texture, Kind::Timbers, spikes);
        }
        ironwork(0x10AD359B75833A41ULL, Kind::Timbers, {turned(9.0F * c, 23.0F * c, 0.0F, 1.0F, 0.0F, 1.0F, 8.6F * c)});
        ironwork(0x6B003D8E27CD48D3ULL, Kind::Timbers, {turned(12.5F * c, 19.8F * c, 2.0F * c, 1.0F, 2.0F * c, 1.0F, 7.6F * c)});
        ironwork(0x93A6D97D0EDF5E0BULL, Kind::Timbers, {turned(26.0F * a, 37.0F * a, 1.0F * b, 1.0F, 1.0F * b, 1.0F, 13.5F * a), turned(91.0F * a, 102.0F * a, 1.0F * b, 1.0F, 1.0F * b, 1.0F, 13.5F * a)});
        // The Gerudos' gateway: a grille of round bars
        ironwork(0xACBCF1BCE50CC27DULL, Kind::Timbers, {turned(11.0F * b, 21.0F * b, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F), turned(43.0F * b, 53.0F * b, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F),
                                     along(turned(11.0F * b, 21.0F * b, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F)), along(turned(43.0F * b, 53.0F * b, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F))});
        // Barbed wire, in the lower half of the field's fence picture
        list.push_back({.Texture = 0x74CCDC6A5C01A3F8ULL, .Make = Kind::Wire, .Top = 0.505F, .LeastAcross = 0.4F, .LeastDown = 0.4F, .Shade = {1.2F, 0.75F, 0.5F}});
        // ... and the rows that close the field when Link is grown, joined to it: taller, with four wires
        list.push_back({.Texture = 0x649778A9FD71AAB2ULL, .Make = Kind::Wire, .LeastAcross = 0.4F, .LeastDown = 0.4F, .Shade = {1.2F, 0.75F, 0.5F},
                        .Wires = {0.120F, 0.245F, 0.385F, 0.487F}, .Placed = true});
        return list;
    }());   // (for as long as the program runs: other threads read it)
    return recipes;
}
// Flat strips that only cap one of the fences above: not drawn with it
inline bool CapsAFence(uint64_t texture) { return texture == 0x6EFF58BEC75180B3ULL || texture == 0x64F3AD73588AFED4ULL; }

namespace Detail {
using V3 = std::array<double, 3>;
using V2 = std::array<double, 2>;
inline V3 Add(const V3 &a, const V3 &b, double k = 1.0) { return {a[0] + k * b[0], a[1] + k * b[1], a[2] + k * b[2]}; }
inline V3 Scale(const V3 &a, double k) { return {a[0] * k, a[1] * k, a[2] * k}; }
inline double Dot(const V3 &a, const V3 &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline V3 Cross(const V3 &a, const V3 &b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
inline double Length(const V3 &a) { return std::sqrt(Dot(a, a)); }
inline double Between(const V3 &a, const V3 &b) { return Length(Add(a, b, -1.0)); }
inline V3 Unit(const V3 &a) { return Scale(a, 1.0 / std::max(Length(a), 1.0e-9)); }
inline V3 Mix(const V3 &a, const V3 &b, double t) { return Add(Scale(a, 1.0 - t), b, t); }
inline V3 At(const Corner &c) { return {c.Position[0], c.Position[1], c.Position[2]}; }
inline V3 Facing(const Triangle &t) { return Unit(Cross(Add(At(t[1]), At(t[0]), -1.0), Add(At(t[2]), At(t[0]), -1.0))); }

// The same scenery built twice is the same: numbers of its own, from a seed
struct Random {
    uint32_t State = 0x2545F491U;
    double Next() {
        State ^= State << 13U, State ^= State >> 17U, State ^= State << 5U;
        return static_cast<double>(State % 1000003U) / 1000003.0;
    }
    double In(double low, double high) { return low + (high - low) * Next(); }
    double Normal(double wide) {
        const double u = std::max(Next(), 1.0e-9), v = Next();
        return wide * std::sqrt(-2.0 * std::log(u)) * std::cos(2.0 * std::numbers::pi * v);
    }
};

// Triangles that carry on from one another, in space and in the picture, and face one way: one sheet of it. A
// place in the picture is a place in space, on the triangle there or, past the sheet's edge, on the nearest one's
// plane.
struct Sheet {
    struct Face {
        size_t Number = 0U;       // of the given triangles
        double Inverse[3][3]{};   // the corners' shares of a place in the picture
        V3 P[3]{}, C[3]{};
        V2 St[3]{};
        double Alpha = 1.0;
        int Twist = -1;           // the panel it is half of, when that is not flat
    };
    // A panel of two triangles whose far edge is turned from its near one: ruled both ways, so that what runs straight
    // along it or down it meets
    struct Panel {
        V2 Low{}, High{};
        V3 P[2][2]{};             // by across, then down
        V3 At(double s, double t) const {
            const double x = (s - Low[0]) / (High[0] - Low[0]), y = (t - Low[1]) / (High[1] - Low[1]);
            return Add(Add(Add(Scale(P[0][0], (1.0 - x) * (1.0 - y)), P[1][0], x * (1.0 - y)), P[0][1], (1.0 - x) * y), P[1][1], x * y);
        }
    };
    std::vector<Panel> Panels;
    std::vector<Face> Faces;
    V3 N{}, U{}, V{};             // the way it faces; one repeat across and down
    double Across = 1.0, Down = 1.0;
    double Low[2] = {1.0e9, 1.0e9}, High[2] = {-1.0e9, -1.0e9};   // its reach in the picture
    int8_t Normal[3]{};

    std::array<double, 3> Shares(const Face &face, double s, double t) const {
        std::array<double, 3> w{};
        for (size_t i = 0; i < 3U; ++i) w[i] = face.Inverse[i][0] + s * face.Inverse[i][1] + t * face.Inverse[i][2];
        return w;
    }
    const Face &Nearest(double s, double t, std::array<double, 3> &shares) const {
        const Face *best = &Faces.front();
        double most = -1.0e30;
        for (const Face &face : Faces) {
            const auto w = Shares(face, s, t);
            const double least = std::min({w[0], w[1], w[2]});
            if (least > most) most = least, best = &face, shares = w;
            if (least >= 0.0) break;
        }
        return *best;
    }
    V3 Point(double s, double t, double depth) const {
        std::array<double, 3> w{};
        const Face &face = Nearest(s, t, w);
        if (face.Twist >= 0) return Add(Panels[static_cast<size_t>(face.Twist)].At(s, t), N, depth);
        return Add(Add(Add(Scale(face.P[0], w[0]), face.P[1], w[1]), face.P[2], w[2]), N, depth);
    }
    V3 Colour(double s, double t) const {
        std::array<double, 3> w{};
        const Face &face = Nearest(s, t, w);
        double sum = 0.0;
        for (double &value : w) value = std::max(value, 0.0), sum += value;
        return Scale(Add(Add(Scale(face.C[0], w[0]), face.C[1], w[1]), face.C[2], w[2]), 1.0 / std::max(sum, 1.0e-9));
    }
    bool Covers(double s, double t, double slack = 0.0) const {
        for (const Face &face : Faces) {
            const auto w = Shares(face, s, t);
            if (std::min({w[0], w[1], w[2]}) >= -slack) return true;
        }
        return false;
    }
    // Whether a place not on it is straight in front of it or behind it
    bool Behind(const V3 &p) const {
        for (const Face &face : Faces) {
            const V3 u = Add(face.P[1], face.P[0], -1.0), v = Add(face.P[2], face.P[0], -1.0), d = Add(p, face.P[0], -1.0);
            const double uu = Dot(u, u), uv = Dot(u, v), vv = Dot(v, v), square = uu * vv - uv * uv;
            if (square < 1.0e-6) continue;
            const double x = (Dot(d, u) * vv - Dot(d, v) * uv) / square, y = (Dot(d, v) * uu - Dot(d, u) * uv) / square;
            if (x > -1.0e-3 && y > -1.0e-3 && x + y < 1.001) return true;
        }
        return false;
    }
    // Where the line at c across it lies on the sheet, along s (or down t)
    std::vector<V2> Spans(bool alongS, double c) const {
        std::vector<V2> spans;
        for (const Face &face : Faces) {
            double low = -1.0e9, high = 1.0e9;
            for (size_t i = 0; i < 3U && low < high; ++i) {
                const double at = face.Inverse[i][0] + c * face.Inverse[i][alongS ? 2 : 1], per = face.Inverse[i][alongS ? 1 : 2];
                if (std::abs(per) < 1.0e-9) {
                    if (at < 0.0) low = high;
                } else if (per > 0.0) low = std::max(low, -at / per);
                else high = std::min(high, -at / per);
            }
            if (high - low > 1.0e-4) spans.push_back({low, high});
        }
        std::sort(spans.begin(), spans.end());
        std::vector<V2> joined;
        for (const V2 &span : spans)
            if (!joined.empty() && span[0] <= joined.back()[1] + 0.02) joined.back()[1] = std::max(joined.back()[1], span[1]);
            else joined.push_back(span);
        return joined;
    }
    // Where it bends, or its light does, along s or down t: nowhere, if one flat sheet has the picture evenly all over it
    std::vector<double> Bends(size_t along) const {
        const Face &first = Faces.front();
        double worst = 0.0, lit = 0.0;
        std::vector<double> at;
        for (const Face &face : Faces)
            for (size_t i = 0; i < 3U; ++i) {
                const auto w = Shares(first, face.St[i][0], face.St[i][1]);
                worst = std::max(worst, Between(Add(Add(Scale(first.P[0], w[0]), first.P[1], w[1]), first.P[2], w[2]), face.P[i]));
                lit = std::max(lit, Between(Add(Add(Scale(first.C[0], w[0]), first.C[1], w[1]), first.C[2], w[2]), face.C[i]));
                at.push_back(face.St[i][along]);
            }
        if (worst < 0.12 && lit < 0.08) return {};
        std::sort(at.begin(), at.end());
        at.erase(std::unique(at.begin(), at.end(), [](double a, double b) { return b - a < 0.02; }), at.end());
        return at;
    }
    // The place in the picture of a point of it, by its first triangle's plane
    V2 St(const V3 &p) const {
        const V3 d = Add(p, Point(Low[0], Low[1], 0.0), -1.0);
        const double uu = Dot(U, U), vv = Dot(V, V), uv = Dot(U, V), du = Dot(d, U), dv = Dot(d, V), det = uu * vv - uv * uv;
        return {Low[0] + (du * vv - dv * uv) / det, Low[1] + (dv * uu - du * uv) / det};
    }
    V3 Middle() const {
        V3 sum{};
        for (const Face &face : Faces) sum = Add(Add(Add(sum, face.P[0]), face.P[1]), face.P[2]);
        return Scale(sum, 1.0 / static_cast<double>(Faces.size() * 3U));
    }
    double Light() const {
        double sum = 0.0;
        for (const Face &face : Faces)
            for (const V3 &colour : face.C) sum += colour[0] + colour[1] + colour[2];
        return sum / static_cast<double>(Faces.size());
    }
};

// Where either side of what is built between two sheets bends
inline std::vector<double> BothBends(const Sheet &front, const Sheet &back, size_t along) {
    std::vector<double> at = front.Bends(along);
    if (&front == &back) return at;
    for (const double x : back.Bends(along))
        if (x > front.Low[along] && x < front.High[along]) at.push_back(x);
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end(), [](double a, double b) { return b - a < 0.02; }), at.end());
    return at;
}

// Two triangles' sides (each from the corner of its number to the next) that lie on one another for a part of their length
// only, with the picture carrying on over them: by how many repeats it is apart there
inline bool Alongside(const Triangle &one, size_t a, const Triangle &two, size_t b, double (&by)[2], double within = 0.024) {
    const Corner &p = one[a], &q = one[(a + 1U) % 3U], &u = two[b], &v = two[(b + 1U) % 3U];
    const V3 from = At(p), along = Add(At(q), from, -1.0), other = Add(At(v), At(u), -1.0);
    const double length = Length(along), across = Length(other);
    if (length < 3.0 || across < 3.0) return false;
    double low = Dot(Add(At(u), from, -1.0), along) / (length * length), high = Dot(Add(At(v), from, -1.0), along) / (length * length);
    if (std::abs(high - low) < 1.0e-6) return false;
    const double start = low, step = high - low;   // (how far along the second side a place on the first is)
    if (low > high) std::swap(low, high);
    low = std::max(low, 0.0), high = std::min(high, 1.0);
    if ((high - low) * length < 3.0) return false;
    for (const double t : {low, high}) {
        const double other01 = std::clamp((t - start) / step, 0.0, 1.0);
        if (Between(Add(from, along, t), Add(At(u), other, other01)) > 0.4) return false;
        for (size_t k = 0; k < 2U; ++k) {
            const double off = p.St[k] + (q.St[k] - p.St[k]) * t - u.St[k] - (v.St[k] - u.St[k]) * other01;
            if (t == low) by[k] = std::round(off);
            if (std::abs(off - by[k]) > within) return false;
        }
    }
    return true;
}

// Two triangles that lie beside each other in one plane, touching or a splinter's width apart, and would show the picture
// at the same place if either went on over the other: by how many repeats it is apart there
inline bool Continues(const Triangle &one, const Triangle &two, double (&by)[2]) {
    const V3 a = At(one[0]), u = Add(At(one[1]), a, -1.0), v = Add(At(one[2]), a, -1.0), n = Cross(u, v);
    const double square = Dot(n, n);
    if (square < 1.0) return false;
    bool nearBy = false, inside = true;
    V3 middle{};
    for (const Corner &corner : two) middle = Add(middle, At(corner), 1.0 / 3.0);
    for (size_t c = 0; c < 4U; ++c) {
        const V3 d = Add(c < 3U ? At(two[c]) : middle, a, -1.0);
        if (std::abs(Dot(d, n)) > 0.5 * std::sqrt(square)) return false;
        const double along[2] = {Dot(Cross(d, v), n) / square, Dot(Cross(u, d), n) / square};
        if (c == 3U) {
            inside = along[0] > 0.0 && along[1] > 0.0 && along[0] + along[1] < 1.0;
            continue;
        }
        for (size_t k = 0; k < 2U; ++k) {
            const double off = one[0].St[k] + (one[1].St[k] - one[0].St[k]) * along[0] + (one[2].St[k] - one[0].St[k]) * along[1] - two[c].St[k];
            if (c == 0U) by[k] = std::round(off);
            if (std::abs(off - by[k]) > 0.05) return false;
        }
        for (size_t e = 0; e < 3U && !nearBy; ++e) {
            const V3 p = At(one[e]), side = Add(At(one[(e + 1U) % 3U]), p, -1.0);
            const double t = std::clamp(Dot(Add(At(two[c]), p, -1.0), side) / std::max(Dot(side, side), 1.0e-9), 0.0, 1.0);
            nearBy = Between(Add(p, side, t), At(two[c])) < 1.0;
        }
    }
    return nearBy && !inside;
}

// The picture's places moved by whole repeats, so that they carry on from one triangle to the next that lies on in the
// same plane, and what was cut up made whole: a fence cut where its picture repeats is one fence again. `down`: along
// the picture's t as well.
struct Whole {
    std::vector<Triangle> Flat;
    std::vector<std::vector<size_t>> From;   // the given triangles each is made of; none given: they are as they were
    bool Bits = false;                       // some of them were in more pieces than a panel's two halves
};
inline Whole Uncut(const std::vector<Triangle> &given, bool down) {
    struct Side {
        size_t Face, From, To;
        std::array<int, 6> P;
    };
    std::vector<Triangle> flat = given;
    std::vector<Side> sides;
    std::vector<V3> facing;
    const auto measure = [&] {
        sides.clear(), facing.assign(flat.size(), V3{});
        for (size_t i = 0; i < flat.size(); ++i) {
            const Triangle &t = flat[i];
            if (Length(Cross(Add(At(t[1]), At(t[0]), -1.0), Add(At(t[2]), At(t[0]), -1.0))) < 1.0e-3) continue;
            facing[i] = Facing(t);
            const auto place = [&](size_t c) {
                return std::array<int, 3>{static_cast<int>(std::lround(t[c].Position[0] * 4.0F)), static_cast<int>(std::lround(t[c].Position[1] * 4.0F)),
                                          static_cast<int>(std::lround(t[c].Position[2] * 4.0F))};
            };
            for (size_t a = 0; a < 3U; ++a) {
                size_t p = a, q = (a + 1U) % 3U;
                if (place(q) < place(p)) std::swap(p, q);
                const auto from = place(p), to = place(q);
                sides.push_back({i, p, q, {from[0], from[1], from[2], to[0], to[1], to[2]}});
            }
        }
        std::stable_sort(sides.begin(), sides.end(), [](const Side &a, const Side &b) { return a.P < b.P; });
    };
    measure();
    // Where one triangle carries on from another: by how many repeats their pictures are apart there
    struct Link {
        size_t One, Two;
        double By[2];
    };
    const auto links = [&](bool part) {
        std::vector<Link> list;
        for (size_t i = 0; i < flat.size() && part; ++i)
            for (size_t j = i + 1U; j < flat.size(); ++j) {
                if (Dot(facing[i], facing[j]) < 0.999) continue;
                Link link{i, j, {}};
                bool found = false;
                for (size_t side = 0; side < 9U && !found; ++side) found = Alongside(flat[i], side / 3U, flat[j], side % 3U, link.By);
                found = found || Continues(flat[i], flat[j], link.By) || Continues(flat[j], flat[i], link.By);
                if (found && (down || link.By[1] == 0.0)) list.push_back(link);
            }
        for (size_t i = 0; i < sides.size(); ++i)
            for (size_t j = i + 1U; j < sides.size() && sides[j].P == sides[i].P; ++j) {
                const Side &a = sides[i], &b = sides[j];
                if (Dot(facing[a.Face], facing[b.Face]) < 0.7) continue;
                Link link{a.Face, b.Face, {}};
                bool whole = true;
                for (size_t k = 0; k < 2U && whole; ++k) {
                    const double one = flat[a.Face][a.From].St[k] - flat[b.Face][b.From].St[k], two = flat[a.Face][a.To].St[k] - flat[b.Face][b.To].St[k];
                    link.By[k] = std::round(one);
                    whole = std::abs(one - link.By[k]) < 0.024 && std::abs(two - link.By[k]) < 0.024 && (k == 0U || down || link.By[k] == 0.0);
                }
                if (whole) list.push_back(link);
            }
        return list;
    };
    const auto cut = links(false);
    if (std::none_of(cut.begin(), cut.end(), [](const Link &link) { return link.By[0] != 0.0 || link.By[1] != 0.0; })) return {given, {}};
    // Panels, the largest triangle of each first: what lies in its plane and has its picture in the same place
    struct Panel {
        V3 O, N, S, T;   // its picture's corner, the way it faces, and what a step along it is of s and of t
    };
    std::vector<std::pair<double, size_t>> order;
    for (size_t i = 0; i < flat.size(); ++i) {
        const V3 cross = Cross(Add(At(flat[i][1]), At(flat[i][0]), -1.0), Add(At(flat[i][2]), At(flat[i][0]), -1.0));
        if (Length(cross) >= 1.0e-3) order.push_back({-Length(cross), i});
    }
    std::sort(order.begin(), order.end());
    std::vector<Panel> found;
    std::vector<size_t> panels(flat.size(), ~size_t{0});
    for (const auto &[size, i] : order) {
        Triangle &t = flat[i];
        const V3 toward = Facing(t);
        // (a splinter's own corners are too near one another to say which way it faces)
        const double longest = std::max({Between(At(t[0]), At(t[1])), Between(At(t[1]), At(t[2])), Between(At(t[2]), At(t[0]))});
        const double turned = -size / longest < 3.0 ? 0.3 : 0.98;
        const auto fits = [&](const Panel &panel) {
            if (Dot(panel.N, toward) < turned) return false;
            double by[2] = {0.0, 0.0}, places[3][2];
            for (size_t c = 0; c < 3U; ++c) {
                const V3 d = Add(At(t[c]), panel.O, -1.0);
                if (std::abs(Dot(d, panel.N)) > 0.5) return false;
                places[c][0] = Dot(d, panel.S), places[c][1] = Dot(d, panel.T);
                for (size_t k = 0; k < 2U; ++k) {
                    const double off = places[c][k] - t[c].St[k];
                    if (c == 0U) by[k] = std::round(off);
                    if (std::abs(off - by[k]) > 0.012 || (k == 1U && !down && by[k] != 0.0)) return false;
                }
            }
            for (size_t c = 0; c < 3U; ++c)
                for (size_t k = 0; k < 2U; ++k) t[c].St[k] = static_cast<float>(places[c][k]);
            return true;
        };
        for (size_t p = 0; p < found.size() && panels[i] == ~size_t{0}; ++p)
            if (fits(found[p])) panels[i] = p;
        if (panels[i] != ~size_t{0}) continue;
        // (a new one: its own three corners)
        const V3 a = At(t[0]), u = Add(At(t[1]), a, -1.0), v = Add(At(t[2]), a, -1.0), n = Cross(u, v);
        const double square = Dot(n, n);
        const V3 one = Scale(Cross(v, n), 1.0 / square), two = Scale(Cross(n, u), 1.0 / square);
        Panel panel{a, Unit(n), {}, {}};
        panel.S = Add(Scale(one, t[1].St[0] - t[0].St[0]), two, t[2].St[0] - t[0].St[0]);
        panel.T = Add(Scale(one, t[1].St[1] - t[0].St[1]), two, t[2].St[1] - t[0].St[1]);
        const V3 across = Cross(panel.T, panel.N), under = Cross(panel.N, panel.S);
        const double turn = Dot(panel.S, across);
        if (std::abs(turn) < 1.0e-12) continue;
        panel.O = Add(Add(a, across, -t[0].St[0] / turn), under, -t[0].St[1] / Dot(panel.T, under));
        panels[i] = found.size();
        found.push_back(panel);
    }
    // Each panel's parts that meet or overlap, as the few triangles they were cut from
    std::vector<size_t> part(flat.size());
    for (size_t i = 0; i < part.size(); ++i) part[i] = i;
    const std::function<size_t(size_t)> root = [&](size_t i) {
        while (part[i] != i) i = part[i] = part[part[i]];
        return i;
    };
    for (size_t i = 0; i < flat.size(); ++i)
        for (size_t j = i + 1U; j < flat.size(); ++j) {
            if (panels[i] != panels[j] || panels[i] == ~size_t{0}) continue;
            bool meet = true;
            for (size_t k = 0; k < 2U; ++k) {
                const auto [least, most] = std::minmax({flat[i][0].St[k], flat[i][1].St[k], flat[i][2].St[k]});
                const auto [low, high] = std::minmax({flat[j][0].St[k], flat[j][1].St[k], flat[j][2].St[k]});
                meet = meet && least < high + 0.004F && low < most + 0.004F;
            }
            if (meet) part[root(i)] = root(j);
        }
    Whole whole;
    std::vector<size_t> of;   // the panel of each
    for (size_t i = 0; i < flat.size(); ++i) {
        if (root(i) != i) continue;
        std::vector<size_t> all;
        std::vector<Corner> corners;
        double area = 0.0;
        const auto turning = [](const Corner &a, const Corner &b, const Corner &c) {
            return (static_cast<double>(b.St[0]) - a.St[0]) * (static_cast<double>(c.St[1]) - a.St[1]) -
                   (static_cast<double>(b.St[1]) - a.St[1]) * (static_cast<double>(c.St[0]) - a.St[0]);
        };
        for (size_t j = 0; j < flat.size(); ++j)
            if (root(j) == i) {
                all.push_back(j), area += std::abs(turning(flat[j][0], flat[j][1], flat[j][2])) * 0.5;
                corners.insert(corners.end(), flat[j].begin(), flat[j].end());
            }
        const auto asBefore = [&] {
            for (const size_t j : all) whole.Flat.push_back(flat[j]), whole.From.push_back({j}), of.push_back(panels[j]);
        };
        if (all.size() < 2U) {
            asBefore();
            continue;
        }
        // (their outline, the points along its straight sides left out)
        std::sort(corners.begin(), corners.end(), [](const Corner &a, const Corner &b) { return a.St[0] != b.St[0] ? a.St[0] < b.St[0] : a.St[1] < b.St[1]; });
        std::vector<Corner> hull;
        for (const int way : {0, 1}) {
            const size_t start = hull.size();
            for (size_t c = 0; c < corners.size(); ++c) {
                const Corner &corner = corners[way == 0 ? c : corners.size() - 1U - c];
                while (hull.size() >= start + 2U && turning(hull[hull.size() - 2U], hull.back(), corner) <= 0.0) hull.pop_back();
                hull.push_back(corner);
            }
            hull.pop_back();
        }
        for (bool again = true; again && hull.size() > 3U;) {
            again = false;
            for (size_t c = 0; c < hull.size() && !again; ++c) {
                const Corner &before = hull[(c + hull.size() - 1U) % hull.size()], &after = hull[(c + 1U) % hull.size()];
                const double length = std::hypot(after.St[0] - before.St[0], after.St[1] - before.St[1]);
                if (std::abs(turning(before, hull[c], after)) < 0.004 * std::max(length, 0.004)) hull.erase(hull.begin() + static_cast<std::ptrdiff_t>(c)), again = true;
            }
        }
        double outline = 0.0;
        for (size_t c = 2; c < hull.size(); ++c) outline += turning(hull[0], hull[c - 1U], hull[c]) * 0.5;
        if (hull.size() < 3U || hull.size() > 9U || outline <= 0.0 || area < outline * 0.95) {
            asBefore();
            continue;
        }
        // (a point along a side where the picture carries on over it was a corner before the cut)
        const auto carries = [&](const Corner &corner) {
            const float *first = nullptr;
            for (const size_t j : all)
                for (size_t c = 0; c < 3U; ++c) {
                    if (Between(At(flat[j][c]), At(corner)) > 0.05) continue;
                    const float *st = given[j][c].St;
                    if (first == nullptr) first = st;
                    else if (std::abs(st[0] - first[0]) > 0.02F || std::abs(st[1] - first[1]) > 0.02F) return false;
                }
            return true;
        };
        for (size_t c = 0; c < hull.size(); ++c) {
            const Corner a = hull[c], b = hull[(c + 1U) % hull.size()];
            const double length = std::hypot(b.St[0] - a.St[0], b.St[1] - a.St[1]);
            for (const Corner &corner : corners) {
                if (std::abs(turning(a, corner, b)) > 0.004 * length) continue;
                const double along = ((corner.St[0] - a.St[0]) * (b.St[0] - a.St[0]) + (corner.St[1] - a.St[1]) * (b.St[1] - a.St[1])) / length;
                if (along < 0.02 || along > length - 0.02 || !carries(corner)) continue;
                hull.insert(hull.begin() + static_cast<std::ptrdiff_t>(c) + 1, corner);
                break;
            }
        }
        // (and a corner over a side along the picture has one below it there: a panel is upright from repeat to repeat)
        for (size_t c = 0; c < hull.size() && hull.size() < 12U; ++c) {
            const Corner a = hull[c], b = hull[(c + 1U) % hull.size()];
            if (std::abs(a.St[1] - b.St[1]) > 0.02F) continue;
            for (const Corner &over : hull) {
                const float along = (over.St[0] - a.St[0]) / (b.St[0] - a.St[0]);
                if (std::abs(over.St[1] - a.St[1]) < 0.1F || !(along > 0.02F && along < 0.98F)) continue;
                Corner under = a;
                for (size_t k = 0; k < 3U; ++k) under.Position[k] += (b.Position[k] - a.Position[k]) * along;
                for (size_t k = 0; k < 4U; ++k)
                    under.Colour[k] = static_cast<uint8_t>(std::lround(static_cast<float>(a.Colour[k]) + (static_cast<float>(b.Colour[k]) - static_cast<float>(a.Colour[k])) * along));
                for (size_t k = 0; k < 2U; ++k) under.St[k] += (b.St[k] - a.St[k]) * along;
                hull.insert(hull.begin() + static_cast<std::ptrdiff_t>(c) + 1, under);
                break;
            }
        }
        size_t apex = 0U;
        for (double best = -1.0, least = 0.0; const size_t at : std::views::iota(size_t{0}, hull.size())) {
            least = 1.0e9;
            for (size_t c = 2; c < hull.size(); ++c)
                least = std::min(least, turning(hull[at], hull[(at + c - 1U) % hull.size()], hull[(at + c) % hull.size()]));
            if (least > best + 1.0e-6) best = least, apex = at;
        }
        for (size_t c = 2; c < hull.size(); ++c) {
            Triangle made{hull[apex], hull[(apex + c - 1U) % hull.size()], hull[(apex + c) % hull.size()]};
            if (Dot(Facing(made), found[panels[i]].N) < 0.0) std::swap(made[1], made[2]);
            whole.Flat.push_back(made), of.push_back(panels[i]);
            whole.From.push_back(c == 2U ? all : std::vector<size_t>{});
            whole.Bits = whole.Bits || all.size() > 2U;
        }
    }
    flat = std::move(whole.Flat), panels = std::move(of);
    // Panels that lie one over another, a little apart: layers, each with corners of its own
    std::set<std::pair<size_t, size_t>> layers;
    for (size_t i = 0; i < flat.size(); ++i) {
        const Triangle &t = flat[i];
        const V3 n = Facing(t), middle = Scale(Add(Add(At(t[0]), At(t[1])), At(t[2])), 1.0 / 3.0);
        for (size_t j = 0; j < flat.size(); ++j) {
            const V3 facingToo = Facing(flat[j]), a = At(flat[j][0]);
            const double off = Dot(Add(a, middle, -1.0), facingToo);
            if (panels[i] == panels[j] || Dot(n, facingToo) < 0.95 || std::abs(off) < 0.5 || std::abs(off) > 2.5) continue;
            const V3 there = Add(Add(middle, facingToo, off), a, -1.0), u = Add(At(flat[j][1]), a, -1.0), v = Add(At(flat[j][2]), a, -1.0);
            const double uu = Dot(u, u), uv = Dot(u, v), vv = Dot(v, v), square = uu * vv - uv * uv;
            if (square < 1.0e-6) continue;
            const double x = (Dot(there, u) * vv - Dot(there, v) * uv) / square, y = (Dot(there, v) * uu - Dot(there, u) * uv) / square;
            if (x > 0.0 && y > 0.0 && x + y < 1.0) layers.emplace(panels[i], panels[j]), layers.emplace(panels[j], panels[i]);
        }
    }
    // Whether a corner is one of another panel's too, which faces the same way
    const auto met = [&](size_t of, const Corner &corner, const V3 &toward) {
        for (size_t k = 0; k < flat.size(); ++k) {
            if (panels[k] == panels[of] || Dot(Facing(flat[k]), toward) < 0.95) continue;
            for (const Corner &other : flat[k])
                if (Between(At(other), At(corner)) < 0.05) return true;
        }
        return false;
    };
    // (corners a splinter's width apart are one)
    for (size_t i = 0; i < flat.size(); ++i)
        for (size_t j = i + 1U; j < flat.size(); ++j) {
            if (panels[i] == panels[j] || Dot(Facing(flat[i]), Facing(flat[j])) < 0.7 || layers.contains({panels[i], panels[j]})) continue;
            for (const Corner &one : flat[i])
                for (Corner &two : flat[j]) {
                    const double apart = Between(At(one), At(two));
                    if (apart < 1.0e-6 || apart > 2.0) continue;
                    // (out of line, and joined to a panel of its own already: the next layer's)
                    if (const V3 toward = Facing(flat[i]); std::abs(Dot(Add(At(two), At(one), -1.0), toward)) > 0.5 && Dot(Facing(flat[j]), toward) > 0.95 &&
                                                           (met(i, one, toward) || met(j, two, toward)))
                        continue;
                    float by[2];
                    for (size_t k = 0; k < 2U; ++k) by[k] = std::round(two.St[k] - one.St[k]);
                    if (std::abs(two.St[0] - one.St[0] - by[0]) > 0.06F || std::abs(two.St[1] - one.St[1] - by[1]) > 0.06F) continue;
                    std::copy(one.Position, one.Position + 3, two.Position);
                    for (size_t k = 0; k < 2U; ++k) two.St[k] = one.St[k] + by[k];
                }
        }
    measure();
    // ... and each panel carrying on from the one before it
    std::vector<std::vector<Link>> next(found.size());
    for (const Link &link : links(whole.Bits)) {
        const size_t one = panels[link.One], two = panels[link.Two];
        if (one == two || one == ~size_t{0} || two == ~size_t{0}) continue;
        next[one].push_back({one, two, {link.By[0], link.By[1]}}), next[two].push_back({two, one, {-link.By[0], -link.By[1]}});
    }
    std::vector<bool> done(found.size(), false);
    std::vector<V2> moved(found.size(), V2{0.0, 0.0});
    std::vector<size_t> open;
    for (size_t first = 0; first < found.size(); ++first) {
        if (done[first]) continue;
        done[first] = true, open.push_back(first);
        while (!open.empty()) {
            const size_t from = open.back();
            open.pop_back();
            for (const Link &link : next[from]) {
                if (done[link.Two]) continue;
                moved[link.Two] = {moved[from][0] + link.By[0], moved[from][1] + link.By[1]};
                done[link.Two] = true, open.push_back(link.Two);
            }
        }
    }
    for (size_t i = 0; i < flat.size(); ++i)
        if (panels[i] != ~size_t{0})
            for (Corner &corner : flat[i])
                for (size_t k = 0; k < 2U; ++k) corner.St[k] += static_cast<float>(moved[panels[i]][k]);
    whole.Flat = std::move(flat);
    return whole;
}

// bend: how far (the cosine) one triangle may be turned from the next in the same sheet
// part: also where their sides meet for a part of their length only
inline std::vector<Sheet> Sheets(const std::vector<Triangle> &flat, float top, float foot, double bend = 0.96, bool part = false) {
    struct Side {
        size_t Face;
        std::array<int, 4> St;
        std::array<int, 6> P;
        bool operator<(const Side &other) const { return P != other.P ? P < other.P : St < other.St; }
    };
    std::vector<Sheet::Face> faces(flat.size());
    std::vector<V3> facing(flat.size());
    std::vector<bool> usable(flat.size(), false), outside(flat.size(), false);
    std::vector<Side> sides;
    for (size_t i = 0; i < flat.size(); ++i) {
        const Triangle &t = flat[i];
        const double least = std::min({t[0].St[1], t[1].St[1], t[2].St[1]}), most = std::max({t[0].St[1], t[1].St[1], t[2].St[1]});
        outside[i] = least < top - 0.02 || most > foot + 0.02;
        const double s0 = t[0].St[0], t0 = t[0].St[1], s1 = t[1].St[0], t1 = t[1].St[1], s2 = t[2].St[0], t2 = t[2].St[1];
        const double area = (s1 - s0) * (t2 - t0) - (s2 - s0) * (t1 - t0);
        if (std::abs(area) < 1.0e-5 || Length(Cross(Add(At(t[1]), At(t[0]), -1.0), Add(At(t[2]), At(t[0]), -1.0))) < 1.0e-3) continue;
        Sheet::Face &face = faces[i];
        face.Number = i;
        const double inverse[3][3] = {{s1 * t2 - s2 * t1, t1 - t2, s2 - s1}, {s2 * t0 - s0 * t2, t2 - t0, s0 - s2}, {s0 * t1 - s1 * t0, t0 - t1, s1 - s0}};
        for (size_t a = 0; a < 3U; ++a) {
            for (size_t b = 0; b < 3U; ++b) face.Inverse[a][b] = inverse[a][b] / area;
            face.P[a] = At(t[a]);
            face.St[a] = {t[a].St[0], t[a].St[1]};
            for (size_t b = 0; b < 3U; ++b) face.C[a][b] = t[a].Colour[b] / 255.0;
        }
        face.Alpha = t[0].Colour[3];
        facing[i] = Facing(t);
        usable[i] = true;
        for (size_t a = 0; a < 3U; ++a) {
            const Corner *p = &t[a], *q = &t[(a + 1U) % 3U];
            const auto place = [](const Corner &c) {
                return std::array<int, 3>{static_cast<int>(std::lround(c.Position[0] * 4.0F)), static_cast<int>(std::lround(c.Position[1] * 4.0F)),
                                          static_cast<int>(std::lround(c.Position[2] * 4.0F))};
            };
            if (place(*q) < place(*p)) std::swap(p, q);
            const auto from = place(*p), to = place(*q);
            sides.push_back({i,
                             {static_cast<int>(std::lround(p->St[0] * 64.0F)), static_cast<int>(std::lround(p->St[1] * 64.0F)),
                              static_cast<int>(std::lround(q->St[0] * 64.0F)), static_cast<int>(std::lround(q->St[1] * 64.0F))},
                             {from[0], from[1], from[2], to[0], to[1], to[2]}});
        }
    }
    std::sort(sides.begin(), sides.end());
    std::vector<size_t> parent(flat.size());
    for (size_t i = 0; i < parent.size(); ++i) parent[i] = i;
    const std::function<size_t(size_t)> root = [&](size_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    const auto same = [&](size_t i, size_t j) {   // the same place in the picture at both ends, but for a rounding
        for (size_t k = 0; k < 4U; ++k)
            if (std::abs(sides[i].St[k] - sides[j].St[k]) > 1) return false;
        return true;
    };
    std::vector<Sheet::Panel> panels;
    for (size_t i = 0; i < sides.size(); ++i)
        for (size_t j = i + 1U; j < sides.size() && sides[j].P == sides[i].P; ++j) {
            Sheet::Face &one = faces[sides[i].Face], &two = faces[sides[j].Face];
            if (!same(i, j) || one.Twist >= 0 || two.Twist >= 0 || Dot(facing[sides[i].Face], facing[sides[j].Face]) < 0.7) continue;
            Sheet::Panel panel{{1.0e9, 1.0e9}, {-1.0e9, -1.0e9}};
            for (const Sheet::Face *face : {&one, &two})
                for (const V2 &st : face->St)
                    for (size_t k = 0; k < 2U; ++k) panel.Low[k] = std::min(panel.Low[k], st[k]), panel.High[k] = std::max(panel.High[k], st[k]);
            if (panel.High[0] - panel.Low[0] < 0.1 || panel.High[1] - panel.Low[1] < 0.1) continue;
            int found = 0;
            bool square = true;
            for (const Sheet::Face *face : {&one, &two})
                for (size_t c = 0; c < 3U; ++c) {
                    size_t at[2];
                    for (size_t k = 0; k < 2U; ++k) {
                        at[k] = face->St[c][k] - panel.Low[k] > panel.High[k] - face->St[c][k] ? 1U : 0U;
                        square = square && std::min(face->St[c][k] - panel.Low[k], panel.High[k] - face->St[c][k]) < 0.03;
                    }
                    panel.P[at[0]][at[1]] = face->P[c], found |= 1 << (at[0] * 2U + at[1]);
                }
            const double off = Length(Add(Add(panel.P[0][0], panel.P[1][1]), Add(panel.P[0][1], panel.P[1][0]), -1.0));
            if (!square || found != 15 || off < 0.24) continue;
            one.Twist = two.Twist = static_cast<int>(panels.size());
            panels.push_back(panel);
            parent[root(sides[i].Face)] = root(sides[j].Face);
        }
    // To either side of the line a to b in the picture (one turned over onto the other would lie on it there)
    const auto opposite = [&](const V2 &a, const V2 &b, size_t one, size_t two) {
        double side[2];
        for (const size_t k : {size_t{0}, size_t{1}}) {
            const Triangle &t = flat[k == 0U ? one : two];
            const V2 middle{(t[0].St[0] + t[1].St[0] + t[2].St[0]) / 3.0, (t[0].St[1] + t[1].St[1] + t[2].St[1]) / 3.0};
            side[k] = (b[0] - a[0]) * (middle[1] - a[1]) - (b[1] - a[1]) * (middle[0] - a[0]);
        }
        return side[0] * side[1] < 0.0;
    };
    for (size_t i = 0; i < sides.size(); ++i)
        for (size_t j = i + 1U; j < sides.size() && sides[j].P == sides[i].P; ++j) {
            if (!same(i, j) || Dot(facing[sides[i].Face], facing[sides[j].Face]) < bend) continue;
            if (opposite({sides[i].St[0] / 64.0, sides[i].St[1] / 64.0}, {sides[i].St[2] / 64.0, sides[i].St[3] / 64.0}, sides[i].Face, sides[j].Face)) parent[root(sides[i].Face)] = root(sides[j].Face);
        }
    for (size_t i = 0; i < flat.size() && part; ++i)
        for (size_t j = i + 1U; j < flat.size(); ++j) {
            if (!usable[i] || !usable[j] || root(i) == root(j) || Dot(facing[i], facing[j]) < 0.999) continue;
            for (size_t side = 0; side < 9U; ++side)
                if (double by[2]; Alongside(flat[i], side / 3U, flat[j], side % 3U, by, 0.01) && by[0] == 0.0 && by[1] == 0.0 &&
                    opposite({flat[i][side / 3U].St[0], flat[i][side / 3U].St[1]}, {flat[i][(side / 3U + 1U) % 3U].St[0], flat[i][(side / 3U + 1U) % 3U].St[1]}, i, j)) {
                    parent[root(i)] = root(j);
                    break;
                }
            if (double by[2]; root(i) != root(j) && (Continues(flat[i], flat[j], by) || Continues(flat[j], flat[i], by)) && by[0] == 0.0 && by[1] == 0.0) parent[root(i)] = root(j);
        }
    // (a sheet that runs out of that part of the picture shows something else besides: none of it)
    std::vector<bool> mixed(flat.size(), false);
    for (size_t i = 0; i < flat.size(); ++i)
        if (usable[i] && outside[i]) mixed[root(i)] = true;
    std::vector<Sheet> sheets;
    std::vector<size_t> number(flat.size(), ~size_t{0});
    for (size_t i = 0; i < flat.size(); ++i) {
        if (!usable[i] || mixed[root(i)]) continue;
        const size_t r = root(i);
        if (number[r] == ~size_t{0}) number[r] = sheets.size(), sheets.emplace_back();
        Sheet &sheet = sheets[number[r]];
        sheet.Faces.push_back(faces[i]);
        sheet.N = Add(sheet.N, Cross(Add(faces[i].P[1], faces[i].P[0], -1.0), Add(faces[i].P[2], faces[i].P[0], -1.0)));
        for (const Corner &corner : flat[i])
            for (size_t k = 0; k < 2U; ++k)
                sheet.Low[k] = std::min<double>(sheet.Low[k], corner.St[k]), sheet.High[k] = std::max<double>(sheet.High[k], corner.St[k]);
        std::copy(flat[i][0].Normal, flat[i][0].Normal + 3, sheet.Normal);
    }
    for (Sheet &sheet : sheets) {
        sheet.N = Unit(sheet.N);
        const Sheet::Face &face = sheet.Faces.front();
        for (size_t i = 0; i < 3U; ++i) sheet.U = Add(sheet.U, face.P[i], face.Inverse[i][1]), sheet.V = Add(sheet.V, face.P[i], face.Inverse[i][2]);
        if (std::any_of(sheet.Faces.begin(), sheet.Faces.end(), [](const Sheet::Face &one) { return one.Twist >= 0; })) sheet.Panels = panels;
        if (face.Twist >= 0) {
            const Sheet::Panel &panel = panels[static_cast<size_t>(face.Twist)];
            sheet.U = Scale(Add(Add(panel.P[1][0], panel.P[1][1]), Add(panel.P[0][0], panel.P[0][1]), -1.0), 0.5 / (panel.High[0] - panel.Low[0]));
            sheet.V = Scale(Add(Add(panel.P[0][1], panel.P[1][1]), Add(panel.P[0][0], panel.P[1][0]), -1.0), 0.5 / (panel.High[1] - panel.Low[1]));
        }
        sheet.Across = Length(sheet.U), sheet.Down = Length(sheet.V);
    }
    return sheets;
}

// The nearest solid texel to each clear one of a picture, no more than a few texels off
struct Solids {
    int Width = 0, Height = 0;
    std::vector<std::array<int8_t, 2>> Step;
    std::vector<int8_t> Beside[2];   // the nearest along s only, and down t only
    explicit Solids(const Picture *picture) {
        if (picture == nullptr || !picture->Valid()) return;
        Width = picture->Width, Height = picture->Height;
        Step.assign(static_cast<size_t>(Width) * static_cast<size_t>(Height), {0, 0});
        for (auto &beside : Beside) beside.assign(Step.size(), 0);
        constexpr int kReach = 6;
        std::vector<std::array<int, 3>> order;
        for (int y = -kReach; y <= kReach; ++y)
            for (int x = -kReach; x <= kReach; ++x) order.push_back({x * x + y * y, x, y});
        std::sort(order.begin(), order.end());
        for (int y = 0; y < Height; ++y)
            for (int x = 0; x < Width; ++x) {
                if (picture->Texel(x, y)[3] > 127) continue;
                for (int way = 0; way < 2; ++way)
                    for (int step = 1; step <= 2 * kReach && Beside[way][static_cast<size_t>(y) * static_cast<size_t>(Width) + static_cast<size_t>(x)] == 0; ++step)
                        for (const int to : {step, -step})
                            if (picture->Texel(x + (way == 0 ? to : 0), y + (way == 0 ? 0 : to))[3] > 127) {
                                Beside[way][static_cast<size_t>(y) * static_cast<size_t>(Width) + static_cast<size_t>(x)] = static_cast<int8_t>(to);
                                break;
                            }
                for (const auto &[distant, dx, dy] : order)
                    if (distant > 0 && picture->Texel(x + dx, y + dy)[3] > 127) {
                        Step[static_cast<size_t>(y) * static_cast<size_t>(Width) + static_cast<size_t>(x)] = {static_cast<int8_t>(dx), static_cast<int8_t>(dy)};
                        break;
                    }
            }
    }
    // grain: 0, along s; 1, down t: that way first; -2: where it is
    V2 On(const V2 &st, int grain = -1) const {
        if (Step.empty() || grain == -2) return st;
        const double u = st[0] * Width, v = st[1] * Height;
        const int x = static_cast<int>(std::floor(u)), y = static_cast<int>(std::floor(v));
        const size_t at = static_cast<size_t>((y % Height + Height) % Height) * static_cast<size_t>(Width) + static_cast<size_t>((x % Width + Width) % Width);
        if (grain >= 0 && Beside[grain][at] != 0)
            return grain == 0 ? V2{(x + Beside[0][at] + 0.5) / Width, st[1]} : V2{st[0], (y + Beside[1][at] + 0.5) / Height};
        const auto &step = Step[at];
        if (step[0] == 0 && step[1] == 0) return st;
        return {(x + step[0] + 0.5) / Width, (y + step[1] + 0.5) / Height};
    }
};

// Points, colours and picture places made into triangles for one card and the one behind it
struct Painter {
    const Sheet &Front, &Back;
    const float (&Shade)[3];
    std::vector<Corner> *Out;
    const Solids &Kept;
    std::vector<size_t> *Parts = nullptr;
    void Begin() const {
        if (Parts != nullptr) Parts->push_back(Out->size());
    }

    Corner Make(const V3 &p, const V2 &place, const V2 &over, const V3 &normal, double light, int grain) const {
        const V3 n = Unit(normal), front = Front.Colour(over[0], over[1]), back = Back.Colour(over[0], over[1]);
        const double out = Dot(n, Front.N), up = n[1];
        const auto weight = [](double value) { return value > 0.0 ? std::pow(value, 1.3) : 0.0; };
        const double a = weight(out), b = weight(-out), c = weight(up), d = weight(-up), e = std::max(0.0, 1.0 - a - b - c - d);
        Corner corner{};
        for (size_t i = 0; i < 3U; ++i) {
            const double most = std::max(front[i], back[i]);
            const double value = (a * front[i] + b * back[i] + c * most * Shade[0] + d * most * Shade[2] + e * most * Shade[1]) /
                                 (a + b + c + d + e) * light;
            corner.Position[i] = static_cast<float>(p[i]);
            corner.Colour[i] = static_cast<uint8_t>(std::lround(std::clamp(value, 0.0, 1.0) * 255.0));
            corner.Normal[i] = (out >= 0.0 ? Front : Back).Normal[i];
        }
        corner.Colour[3] = static_cast<uint8_t>(Front.Faces.front().Alpha);
        const V2 st = Kept.On(place, grain);
        corner.St[0] = static_cast<float>(st[0]), corner.St[1] = static_cast<float>(st[1]);
        return corner;
    }
    // One corner of a surface to be: where it is, where in the picture, and which place's colour it takes
    struct Knot {
        V3 P{};
        V2 St{}, Over{};
        double Light = 1.0;
        int Grain = -1;   // the way its timber runs in the picture
    };
    // Four in a ring; turned: seen from the other side. smooth: each with its own way of facing
    void Quad(const Knot (&k)[4], bool turned, const V3 *smooth = nullptr) const {
        V3 n = Cross(Add(k[2].P, k[0].P, -1.0), Add(k[3].P, k[1].P, -1.0));
        if (turned) n = Scale(n, -1.0);
        for (const std::array<int, 3> &half : {std::array<int, 3>{0, 1, 2}, std::array<int, 3>{0, 2, 3}}) {
            std::array<int, 3> order = half;
            if (turned) std::swap(order[1], order[2]);
            if (Length(Cross(Add(k[order[1]].P, k[order[0]].P, -1.0), Add(k[order[2]].P, k[order[0]].P, -1.0))) < 1.0e-7) continue;
            for (const int i : order) Out->push_back(Make(k[i].P, k[i].St, k[i].Over, smooth != nullptr ? smooth[i] : n, k[i].Light, k[i].Grain));
        }
    }
    void Fan(const std::vector<Knot> &ring, const V3 &outward, bool turned) const {
        for (size_t k = 1U; k + 1U < ring.size(); ++k) {
            std::array<size_t, 3> corner{0U, k, k + 1U};
            if (turned) std::swap(corner[1], corner[2]);
            for (const size_t i : corner) Out->push_back(Make(ring[i].P, ring[i].St, ring[i].Over, outward, ring[i].Light, ring[i].Grain));
        }
    }
    // The skin over sections one after another, all of it the same way round, so that none of it is inside out where
    // they turn sharply. True if that is against their order.
    bool Skin(const std::vector<std::vector<Knot>> &rings, const std::vector<std::vector<V3>> *facing = nullptr) const {
        const size_t sides = rings.front().size();
        std::vector<V3> centre;
        for (const auto &ring : rings) {
            V3 sum{};
            for (const Knot &knot : ring) sum = Add(sum, knot.P, 1.0 / static_cast<double>(sides));
            centre.push_back(sum);
        }
        double outward = 0.0;
        for (size_t i = 0; i + 1U < rings.size(); ++i)
            for (size_t k = 0; k < sides; ++k) {
                const V3 &a = rings[i][k].P, &b = rings[i][(k + 1U) % sides].P, &c = rings[i + 1U][(k + 1U) % sides].P, &d = rings[i + 1U][k].P;
                outward += Dot(Cross(Add(c, a, -1.0), Add(d, b, -1.0)), Add(Scale(Add(Add(a, b), Add(c, d)), 0.25), Scale(Add(centre[i], centre[i + 1U]), 0.5), -1.0));
            }
        const bool turned = outward < 0.0;
        for (size_t i = 0; i + 1U < rings.size(); ++i)
            for (size_t k = 0; k < sides; ++k) {
                const size_t next = (k + 1U) % sides;
                if (facing == nullptr) {
                    Quad({rings[i][k], rings[i][next], rings[i + 1U][next], rings[i + 1U][k]}, turned);
                    continue;
                }
                const V3 smooth[4] = {(*facing)[i][k], (*facing)[i][next], (*facing)[i + 1U][next], (*facing)[i + 1U][k]};
                Quad({rings[i][k], rings[i][next], rings[i + 1U][next], rings[i + 1U][k]}, turned, smooth);
            }
        return turned;
    }
};

// Where along a timber a ring of it sits, and how much of its width and depth it has there
struct Stop {
    double At = 0.0, Wide = 1.0, Deep = 1.0;
};
// A timber's end: a little off its line (depth, across), or cut on a corner's plane where it turns one
struct End {
    V2 Lean{};
    bool Mitred = false;
    V3 On{}, Normal{};
};
inline double ToAndFro(double a, double low, double high) {
    const double wide = high - low;
    double x = std::fmod((a - low) / wide, 2.0);
    if (x < 0.0) x += 2.0;
    return low + wide * (x <= 1.0 ? x : 2.0 - x);
}

struct Carpenter {
    Painter Paint;
    double TexelsAcross, TexelsDown;
    std::vector<V3> *Welds;

    V3 Weld(const V3 &p) const {
        for (const V3 &other : *Welds)
            if (Between(p, other) < 0.2) return other;
        Welds->push_back(p);
        return p;
    }
    // A squared, bevelled timber through its stops. c: its edges in the picture, d: its back and front. The picture
    // is folded round its edges, one texel in from them.
    void Bar(bool rail, const std::vector<Stop> &stops, double c0, double c1, double d0, double d1, double bevel, const End (&ends)[2],
             const float (&plain)[2], bool flush = false) const {
        Paint.Begin();
        const Sheet &sheet = Paint.Front;
        const double size = rail ? sheet.Down : sheet.Across, other = rail ? sheet.Across : sheet.Down;
        const double width = c1 - c0, middle = (c0 + c1) * 0.5, centre = (d0 + d1) * 0.5;
        bevel = std::min({bevel, width * size * 0.3, (d1 - d0) * 0.3});
        const double cut = bevel / size, edge = flush ? 0.0 : std::min(0.9 / (rail ? TexelsDown : TexelsAcross), width * 0.2);
        const double fold = std::min((d1 - d0 - 2.0 * bevel) / size, width * 0.42);
        double profile[8][3] = {{c0 + cut, d1, c0 + edge + cut * 0.35}, {c1 - cut, d1, c1 - edge - cut * 0.35},
                                      {c1, d1 - bevel, c1 - edge},            {c1, d0 + bevel, c1 - edge - fold},
                                      {c1 - cut, d0, c1 - edge - cut * 0.35}, {c0 + cut, d0, c0 + edge + cut * 0.35},
                                      {c0, d0 + bevel, c0 + edge + fold},     {c0, d1 - bevel, c0 + edge}};
        const V3 along = Unit(rail ? sheet.U : sheet.V);
        if (flush) profile[0][2] = profile[5][2] = profile[0][0], profile[1][2] = profile[4][2] = profile[1][0];
        const auto picture = [&](double a, double c) {
            if (plain[1] > plain[0]) a = ToAndFro(a, plain[0], plain[1]);
            return rail ? V2{a, c} : V2{c, a};
        };
        std::vector<std::vector<Painter::Knot>> rings(stops.size(), std::vector<Painter::Knot>(8U));
        for (size_t i = 0; i < stops.size(); ++i) {
            const double share = stops.back().At > stops.front().At ? (stops[i].At - stops.front().At) / (stops.back().At - stops.front().At) : 0.0;
            const End *end = i == 0U ? &ends[0] : i + 1U == stops.size() ? &ends[1] : nullptr;
            for (size_t k = 0; k < 8U; ++k) {
                const double lean[2] = {ends[0].Lean[0] * (1.0 - share) + ends[1].Lean[0] * share, ends[0].Lean[1] * (1.0 - share) + ends[1].Lean[1] * share};
                const double c = middle + (profile[k][0] - middle) * stops[i].Wide, d = centre + (profile[k][1] - centre) * stops[i].Deep + lean[0];
                double a = stops[i].At;
                V3 p = rail ? sheet.Point(a, c + lean[1] / size, d) : sheet.Point(c + lean[1] / size, a, d);
                if (end != nullptr && end->Mitred) {
                    const double slide = -Dot(Add(p, end->On, -1.0), end->Normal) / Dot(along, end->Normal);
                    p = Weld(Add(p, along, slide)), a += slide / other;
                }
                const double grown = std::max(stops[i].Wide, 1.0), reach = (c1 - middle) * grown - edge;
                const double across = std::clamp(middle + (profile[k][2] - middle) * stops[i].Wide, middle - reach, middle + reach);
                rings[i][k] = {p, picture(a, across), rail ? V2{a, c} : V2{c, a}, 1.0, rail ? 0 : 1};
            }
        }
        const bool turned = Paint.Skin(rings);
        for (int end = 0; end < 2; ++end) {   // the sawn ends: a small patch from inside the timber's own picture
            const auto &ring = end == 0 ? rings.front() : rings.back();
            const Stop &stop = end == 0 ? stops.front() : stops.back();
            const double sign = end == 0 ? -1.0 : 1.0, turn = std::min(other > 0.0 ? size / other : 1.0, 1.0);
            std::vector<Painter::Knot> cap(ring.begin(), ring.end());
            for (size_t k = 0; k < 8U; ++k) {
                const double in = 0.016 + 0.11 * turn * (profile[k][1] - d0) / std::max(d1 - d0, 1.0e-6);
                cap[k].St = picture(stop.At - sign * in, std::clamp(profile[k][0], c0 + std::min(2.0 * edge, width * 0.3), c1 - std::min(2.0 * edge, width * 0.3)));
                cap[k].Light = 0.92;
            }
            Paint.Fan(cap, ends[end].Mitred ? Scale(ends[end].Normal, Dot(ends[end].Normal, along) * sign > 0.0 ? 1.0 : -1.0) : Scale(along, sign), (end == 0) != turned);
        }
    }
    // An upright board broken off along the edge painted across its top. c: its edges in the picture, a: its top and foot,
    // d: its back and front
    void Ragged(double c0, double c1, double a0, double a1, double d0, double d1, double bevel, const std::vector<double> &bends, const Picture &picture, Random &random) const {
        Paint.Begin();
        const Sheet &sheet = Paint.Front;
        const double w = picture.Width, h = picture.Height, repeat = std::floor(a0);
        bevel = std::min({bevel, (c1 - c0) * sheet.Across * 0.3, (d1 - d0) * 0.3});
        const double cut = bevel / sheet.Across, foot = a1 - 1.5 / h;
        struct Place {
            double S, Top, Behind;   // how high its front and its back are
            bool Edge;
        };
        const auto top = [&](double s) {
            const int column = static_cast<int>(std::floor(s * w));
            int row = static_cast<int>(std::floor((a0 - repeat) * h));
            // (a dot of paint on its own above the edge is not the board)
            const auto painted = [&](int at) { return at >= picture.Height || picture.Texel(column, at)[3] > 127; };
            while (row < picture.Height && !(painted(row) && painted(row + 1) && painted(row + 2))) ++row;
            return std::min(std::max(a0, repeat + row / h), foot);
        };
        std::vector<Place> all{{c0 + cut, top(c0 + cut), 0.0, false}};
        for (double s = (std::floor((c0 + cut) * w) + 0.5) / w; s < c1 - cut - 0.2 / w; s += 1.0 / w)
            if (s > c0 + cut + 0.2 / w) all.push_back({s, top(s), 0.0, false});
        all.push_back({c1 - cut, top(c1 - cut), 0.0, false});
        std::vector<Place> places;
        for (size_t i = 0; i < all.size(); ++i)   // (nothing where it goes straight on)
            if (i == 0U || i + 1U == all.size() || std::abs(all[i].Top - all[i - 1U].Top) > 1.0e-6 || std::abs(all[i].Top - all[i + 1U].Top) > 1.0e-6) places.push_back(all[i]);
        for (Place &place : places) place.Behind = std::min(place.Top + random.Next() * 0.9 / h, foot);
        places.insert(places.begin(), {c0, places.front().Top, places.front().Behind, true});
        places.push_back({c1, places.back().Top, places.back().Behind, true});
        double lowest = a0;
        for (const Place &place : places) lowest = std::max(lowest, place.Behind);
        std::vector<double> rows{0.0};   // (its top, then where the ground bends it, then its foot)
        for (const double x : bends)
            if (x > lowest + 0.02 && x < a1 - 0.02) rows.push_back(x);
        rows.push_back(a1);
        const auto knot = [&](size_t i, size_t row, bool front, double in = 0.0) {
            const Place &place = places[i];
            const double t = row == 0U ? (front ? place.Top : place.Behind) : rows[row], d = front ? d1 - (place.Edge ? bevel : 0.0) : d0 + (place.Edge ? bevel : 0.0);
            return Painter::Knot{sheet.Point(place.S, t, d), {place.S, row == 0U ? std::min(t + 1.2 / h + in, a1) : row + 1U == rows.size() ? t - in : t}, {place.S, t}, 1.0, 1};
        };
        const bool turned = Dot(Cross(sheet.U, sheet.V), sheet.N) < 0.0;
        const size_t last = places.size() - 1U, end = rows.size() - 1U;
        const double through = std::min((d1 - d0) / sheet.Down, 0.08);
        for (size_t i = 0; i < last; ++i) {
            for (size_t row = 0; row < end; ++row) {
                Paint.Quad({knot(i, row, true), knot(i + 1U, row, true), knot(i + 1U, row + 1U, true), knot(i, row + 1U, true)}, turned);
                Paint.Quad({knot(i, row, false), knot(i + 1U, row, false), knot(i + 1U, row + 1U, false), knot(i, row + 1U, false)}, !turned);
            }
            Paint.Quad({knot(i, 0U, false, through), knot(i + 1U, 0U, false, through), knot(i + 1U, 0U, true), knot(i, 0U, true)}, turned);
            Paint.Quad({knot(i + 1U, end, false, through), knot(i, end, false, through), knot(i, end, true), knot(i + 1U, end, true)}, turned);
        }
        for (size_t row = 0; row < end; ++row) {
            Paint.Quad({knot(0U, row + 1U, false), knot(0U, row, false), knot(0U, row, true), knot(0U, row + 1U, true)}, turned);
            Paint.Quad({knot(last, row, false), knot(last, row + 1U, false), knot(last, row + 1U, true), knot(last, row, true)}, turned);
        }
    }
    // A round bar through its stops; its depth need not be its width
    void Rod(bool rail, const std::vector<Stop> &stops, double c0, double c1, double d0, double d1, int sides) const {
        Paint.Begin();
        const Sheet &sheet = Paint.Front;
        const double middle = (c0 + c1) * 0.5, half = (c1 - c0) * 0.5, centre = (d0 + d1) * 0.5, deep = (d1 - d0) * 0.5;
        std::vector<std::vector<Painter::Knot>> rings;
        std::vector<std::vector<V3>> facing;
        const V3 across = Unit(rail ? sheet.V : sheet.U);
        for (const Stop &stop : stops) {
            auto &ring = rings.emplace_back();
            auto &faces = facing.emplace_back();
            for (int k = 0; k < sides; ++k) {
                const double angle = 2.0 * std::numbers::pi * (k + 0.5) / sides, x = std::cos(angle), y = std::sin(angle);
                const double c = middle + half * stop.Wide * x, d = centre + deep * stop.Deep * y, shown = middle + half * stop.Wide * 0.72 * x;
                const V3 p = rail ? sheet.Point(stop.At, c, d) : sheet.Point(c, stop.At, d);
                ring.push_back({p, rail ? V2{stop.At, shown} : V2{shown, stop.At}, rail ? V2{stop.At, c} : V2{c, stop.At}, 1.0});
                faces.push_back(Add(Scale(across, x), sheet.N, y));
            }
        }
        const bool turned = Paint.Skin(rings, &facing);
        const V3 along = Unit(rail ? sheet.U : sheet.V);
        Paint.Fan(rings.front(), Scale(along, -1.0), !turned);
        Paint.Fan(rings.back(), along, turned);
    }
};

// A round strand through points in space, closed at its ends or joined into a ring. st: where in the picture its
// side at an angle is, at a point's number and length along; over: whose colour it takes there.
struct StrandPoint {
    V3 P{};
    double Radius = 0.3;
    V2 Over{};
    double Light = 1.0;
};
template <class St>
void Strand(const Painter &paint, const std::vector<StrandPoint> &points, int sides, bool ring, const V3 &towards, St &&st) {
    const size_t count = points.size();
    if (count < 2U) return;
    paint.Begin();
    const size_t rows = ring ? count + 1U : count;
    std::vector<std::vector<Painter::Knot>> rings(rows);
    std::vector<std::vector<V3>> facing(rows);
    const auto start = [&](const V3 &along) {
        V3 side = Cross(along, towards);
        if (Length(side) < 0.2) side = Cross(along, std::abs(along[1]) < 0.9 ? V3{0.0, 1.0, 0.0} : V3{1.0, 0.0, 0.0});
        return Unit(side);
    };
    // A ring's sections are each turned a little further, so that the last lands on the first
    double turn = 0.0, whole = 0.0;
    if (ring) {
        const auto way = [&](size_t i) { return Unit(Add(points[(i + 1U) % count].P, points[(i + count - 1U) % count].P, -1.0)); };
        const V3 first = start(way(0U));
        V3 side = first;
        for (size_t i = 1U; i <= count; ++i) {
            const V3 along = way(i % count);
            side = Unit(Add(side, along, -Dot(side, along)));
            whole += Between(points[i % count].P, points[i - 1U].P);
        }
        const double step = 2.0 * std::numbers::pi / sides;
        turn = std::remainder(std::atan2(Dot(Cross(side, first), way(0U)), Dot(side, first)), step);
    }
    V3 side{};
    double run = 0.0;
    for (size_t i = 0; i < rows; ++i) {
        const StrandPoint &point = points[i % count];
        const V3 &before = ring ? points[(i + count - 1U) % count].P : points[i == 0U ? 0U : i - 1U].P;
        const V3 &after = ring ? points[(i + 1U) % count].P : points[std::min(i + 1U, count - 1U)].P;
        const V3 along = Unit(Add(after, before, -1.0));
        if (i == 0U) {
            side = start(along);
        } else {
            side = Add(side, along, -Dot(side, along));
            if (Length(side) < 1.0e-3) side = Cross(along, std::abs(along[1]) < 0.9 ? V3{0.0, 1.0, 0.0} : V3{1.0, 0.0, 0.0});
            run += Between(points[i % count].P, points[i - 1U].P);
        }
        side = Unit(side);
        const V3 out = Cross(side, along);
        for (int k = 0; k < sides; ++k) {
            const double angle = 2.0 * std::numbers::pi * (k + 0.5) / sides, turned = angle - (whole > 0.0 ? turn * run / whole : 0.0);
            const V3 way = Add(Scale(side, std::cos(turned)), out, std::sin(turned));
            rings[i].push_back({Add(point.P, way, point.Radius), st(i % count, angle, run), point.Over, point.Light});
            facing[i].push_back(way);
        }
    }
    if (ring) {   // the last section is the first one
        size_t best = 0U;
        double least = 1.0e30;
        const auto turns = static_cast<size_t>(sides);
        for (size_t m = 0; m < turns; ++m) {
            double worst = 0.0;
            for (size_t k = 0; k < turns; ++k) worst = std::max(worst, Between(rings[rows - 1U][(k + m) % turns].P, rings[0][k].P));
            if (worst < least) least = worst, best = m;
        }
        for (size_t k = 0; k < turns; ++k)
            rings[rows - 1U][(k + best) % turns].P = rings[0][k].P, facing[rows - 1U][(k + best) % turns] = facing[0][k];
    }
    const bool turned = paint.Skin(rings, &facing);
    if (ring) return;
    paint.Fan(rings.front(), Unit(Add(points[0].P, points[1].P, -1.0)), !turned);
    paint.Fan(rings.back(), Unit(Add(points[count - 1U].P, points[count - 2U].P, -1.0)), turned);
}

// ---- Lines traced from a picture's cut-out ----------------------------------------------------------
// A sheet's cut-out drawn larger: which dots are solid, how far each is from the edge, and the line down the middle
// of every strand of it
struct Outline {
    int Width = 0, Height = 0, Times = 1;    // its size in dots; dots to a texel
    int Left = 0, Top = 0;                   // the texel its first dot is in
    int TexelsAcross = 1, TexelsDown = 1;
    std::vector<uint8_t> Solid, Inside;      // Inside: on the sheet at all
    std::vector<float> Red, Green, Depth;    // the picture there; texels to the nearest edge
    size_t Index(int x, int y) const { return static_cast<size_t>(y) * static_cast<size_t>(Width) + static_cast<size_t>(x); }
    bool Has(int x, int y) const { return x >= 0 && y >= 0 && x < Width && y < Height; }
    V2 St(double x, double y) const { return {(x / Times + Left) / TexelsAcross, (y / Times + Top) / TexelsDown}; }
};
// Texels from each marked dot to the nearest unmarked one (Felzenszwalb and Huttenlocher's, a row then a column)
inline std::vector<float> DepthOf(const std::vector<uint8_t> &marked, int width, int height, int times) {
    constexpr double kFar = 1.0e12;
    std::vector<double> square(marked.size());
    for (size_t i = 0; i < marked.size(); ++i) square[i] = marked[i] != 0U ? kFar : 0.0;
    const auto pass = [](double *values, int count, size_t stride, std::vector<double> &f, std::vector<int> &v, std::vector<double> &z) {
        for (int i = 0; i < count; ++i) f[static_cast<size_t>(i)] = values[static_cast<size_t>(i) * stride];
        int k = 0;
        v[0] = 0, z[0] = -kFar, z[1] = kFar;
        for (int q = 1; q < count; ++q) {
            const auto cross = [&](int a) {
                return ((f[static_cast<size_t>(q)] + static_cast<double>(q) * q) - (f[static_cast<size_t>(a)] + static_cast<double>(a) * a)) / (2.0 * (q - a));
            };
            double s = cross(v[static_cast<size_t>(k)]);
            while (k > 0 && s <= z[static_cast<size_t>(k)]) s = cross(v[static_cast<size_t>(--k)]);
            v[static_cast<size_t>(++k)] = q, z[static_cast<size_t>(k)] = s, z[static_cast<size_t>(k) + 1U] = kFar;
        }
        k = 0;
        for (int q = 0; q < count; ++q) {
            while (z[static_cast<size_t>(k) + 1U] < q) ++k;
            const int a = v[static_cast<size_t>(k)];
            values[static_cast<size_t>(q) * stride] = static_cast<double>(q - a) * (q - a) + f[static_cast<size_t>(a)];
        }
    };
    const auto most = static_cast<size_t>(std::max(width, height)) + 2U;
    std::vector<double> f(most), z(most);
    std::vector<int> v(most);
    for (int x = 0; x < width; ++x) pass(square.data() + x, height, static_cast<size_t>(width), f, v, z);
    for (int y = 0; y < height; ++y) pass(square.data() + static_cast<size_t>(y) * static_cast<size_t>(width), width, 1U, f, v, z);
    std::vector<float> depth(marked.size());
    for (size_t i = 0; i < depth.size(); ++i) depth[i] = static_cast<float>(std::sqrt(std::min(square[i], 1.0e8)) / times);
    return depth;
}
inline Outline Trace(const Sheet &sheet, const Picture &picture, int target) {
    Outline out;
    out.TexelsAcross = picture.Width, out.TexelsDown = picture.Height;
    out.Left = static_cast<int>(std::floor(sheet.Low[0] * picture.Width)) - 1, out.Top = static_cast<int>(std::floor(sheet.Low[1] * picture.Height)) - 1;
    const int right = static_cast<int>(std::ceil(sheet.High[0] * picture.Width)) + 1, foot = static_cast<int>(std::ceil(sheet.High[1] * picture.Height)) + 1;
    out.Times = std::clamp(static_cast<int>(std::lround(static_cast<double>(target) / picture.Height)), 2, 5);
    while (out.Times > 1 && static_cast<int64_t>(right - out.Left) * (foot - out.Top) * out.Times * out.Times > 4'000'000) --out.Times;
    out.Width = (right - out.Left) * out.Times, out.Height = (foot - out.Top) * out.Times;
    const size_t count = static_cast<size_t>(out.Width) * static_cast<size_t>(out.Height);
    out.Solid.assign(count, 0U), out.Inside.assign(count, 0U), out.Red.assign(count, 0.0F), out.Green.assign(count, 0.0F);
    for (const Sheet::Face &face : sheet.Faces) {   // the dots each triangle covers
        double low[2] = {1.0e9, 1.0e9}, high[2] = {-1.0e9, -1.0e9};
        // its corners in the picture: where one share is 1 and the others 0
        const double (&m)[3][3] = face.Inverse;
        for (size_t i = 0; i < 3U; ++i) {
            const size_t a = (i + 1U) % 3U, b = (i + 2U) % 3U;
            const double area = m[a][1] * m[b][2] - m[a][2] * m[b][1];
            const double s = (m[a][2] * m[b][0] - m[a][0] * m[b][2]) / area, t = (m[a][0] * m[b][1] - m[a][1] * m[b][0]) / area;
            low[0] = std::min(low[0], s), high[0] = std::max(high[0], s), low[1] = std::min(low[1], t), high[1] = std::max(high[1], t);
        }
        const int x0 = std::max(0, static_cast<int>((low[0] * picture.Width - out.Left) * out.Times) - 1);
        const int x1 = std::min(out.Width - 1, static_cast<int>((high[0] * picture.Width - out.Left) * out.Times) + 1);
        const int y0 = std::max(0, static_cast<int>((low[1] * picture.Height - out.Top) * out.Times) - 1);
        const int y1 = std::min(out.Height - 1, static_cast<int>((high[1] * picture.Height - out.Top) * out.Times) + 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const V2 st = out.St(x + 0.5, y + 0.5);
                const auto w = sheet.Shares(face, st[0], st[1]);
                if (std::min({w[0], w[1], w[2]}) >= -1.0e-6) out.Inside[out.Index(x, y)] = 1U;
            }
    }
    // One repeat of the picture, dot by dot: how solid, and its colour
    const int across = picture.Width * out.Times, down = picture.Height * out.Times;
    struct Dot {
        float Red = 0.0F, Green = 0.0F;
        uint8_t Solid = 0U;
    };
    std::vector<Dot> repeat(static_cast<size_t>(across) * static_cast<size_t>(down));
    for (int y = 0; y < down; ++y)
        for (int x = 0; x < across; ++x) {
            const double u = (x + 0.5) / out.Times - 0.5, v = (y + 0.5) / out.Times - 0.5;
            const int iu = static_cast<int>(std::floor(u)), iv = static_cast<int>(std::floor(v));
            const double fu = u - iu, fv = v - iv;
            double sum[4]{};
            for (int row = 0; row < 2; ++row)
                for (int column = 0; column < 2; ++column) {
                    const uint8_t *texel = picture.Texel(iu + column, iv + row);
                    const double share = (column != 0 ? fu : 1.0 - fu) * (row != 0 ? fv : 1.0 - fv);
                    for (size_t c = 0; c < 4U; ++c) sum[c] += share * texel[c];
                }
            repeat[static_cast<size_t>(y) * static_cast<size_t>(across) + static_cast<size_t>(x)] = {static_cast<float>(sum[0]), static_cast<float>(sum[1]), sum[3] > 100.0 ? uint8_t{1} : uint8_t{0}};
        }
    const auto within = [](int at, int size) { return (at % size + size) % size; };
    for (int y = 0; y < out.Height; ++y)
        for (int x = 0; x < out.Width; ++x) {
            const size_t at = out.Index(x, y);
            if (out.Inside[at] == 0U) continue;
            const Dot &dot = repeat[static_cast<size_t>(within(y + out.Top * out.Times, down)) * static_cast<size_t>(across) +
                                    static_cast<size_t>(within(x + out.Left * out.Times, across))];
            out.Red[at] = dot.Red, out.Green[at] = dot.Green, out.Solid[at] = dot.Solid;
        }
    out.Depth = DepthOf(out.Solid, out.Width, out.Height, out.Times);
    return out;
}
// The cut-out thinned to lines one dot wide (Zhang and Suen's)
inline std::vector<uint8_t> Thinned(const Outline &outline) {
    static constexpr int kX[8] = {0, 1, 1, 1, 0, -1, -1, -1}, kY[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
    std::vector<uint8_t> on = outline.Solid;
    std::vector<size_t> dots, gone;
    for (size_t i = 0; i < on.size(); ++i)
        if (on[i] != 0U) dots.push_back(i);
    for (bool changed = true; changed;) {
        changed = false;
        for (int half = 0; half < 2; ++half) {
            gone.clear();
            for (const size_t i : dots) {
                const int x = static_cast<int>(i % static_cast<size_t>(outline.Width)), y = static_cast<int>(i / static_cast<size_t>(outline.Width));
                int p[8], around = 0, turns = 0;
                for (int k = 0; k < 8; ++k) p[k] = outline.Has(x + kX[k], y + kY[k]) ? on[outline.Index(x + kX[k], y + kY[k])] : 0, around += p[k];
                if (around < 2 || around > 6) continue;
                for (int k = 0; k < 8; ++k) turns += p[k] == 0 && p[(k + 1) % 8] == 1 ? 1 : 0;
                if (turns != 1) continue;
                if (half == 0 ? p[0] * p[2] * p[4] == 0 && p[2] * p[4] * p[6] == 0 : p[0] * p[2] * p[6] == 0 && p[0] * p[4] * p[6] == 0) gone.push_back(i);
            }
            for (const size_t i : gone) on[i] = 0U;
            changed = changed || !gone.empty();
            if (!gone.empty()) std::erase_if(dots, [&](size_t i) { return on[i] == 0U; });
        }
    }
    return on;
}
// The lines as a net: places where they end or meet, and the lines between them (in dots, x then y)
struct Net {
    struct Line {
        size_t A = 0U, B = 0U;
        std::vector<V2> Dots;
    };
    std::vector<V2> Places;
    std::vector<Line> Lines;
    std::vector<int> Meeting() const {   // how many lines each place has
        std::vector<int> count(Places.size(), 0);
        for (const Line &line : Lines) ++count[line.A], ++count[line.B];
        return count;
    }
};
inline Net NetOf(const Outline &outline) {
    const std::vector<uint8_t> on = Thinned(outline);
    constexpr int kNone = -1;
    std::vector<int> place(on.size(), kNone);
    std::vector<uint8_t> fork(on.size(), 0U), seen(on.size(), 0U);
    const auto around = [&](size_t i, auto &&each) {
        const int x = static_cast<int>(i % static_cast<size_t>(outline.Width)), y = static_cast<int>(i / static_cast<size_t>(outline.Width));
        for (int b = -1; b <= 1; ++b)
            for (int a = -1; a <= 1; ++a)
                if ((a != 0 || b != 0) && outline.Has(x + a, y + b) && on[outline.Index(x + a, y + b)] != 0U) each(outline.Index(x + a, y + b));
    };
    const auto dot = [&](size_t i) {
        return V2{static_cast<double>(i % static_cast<size_t>(outline.Width)) + 0.5, static_cast<double>(i / static_cast<size_t>(outline.Width)) + 0.5};
    };
    std::vector<size_t> dots;
    for (size_t i = 0; i < on.size(); ++i) {
        if (on[i] == 0U) continue;
        dots.push_back(i);
        int count = 0;
        around(i, [&](size_t) { ++count; });
        fork[i] = count > 2 ? 1U : 0U;
    }
    Net net;
    for (const size_t i : dots) {   // dots side by side at a fork are one place
        if (fork[i] == 0U || place[i] != kNone) continue;
        const int number = static_cast<int>(net.Places.size());
        std::vector<size_t> stack{i};
        place[i] = number;
        V2 sum{};
        double count = 0.0;
        while (!stack.empty()) {
            const size_t at = stack.back();
            stack.pop_back();
            const V2 p = dot(at);
            sum[0] += p[0], sum[1] += p[1], count += 1.0;
            around(at, [&](size_t j) {
                if (fork[j] != 0U && place[j] == kNone) place[j] = number, stack.push_back(j);
            });
        }
        net.Places.push_back({sum[0] / count, sum[1] / count});
    }
    const auto forksAt = [&](size_t i) {
        std::vector<int> found;
        around(i, [&](size_t j) {
            if (fork[j] != 0U && std::find(found.begin(), found.end(), place[j]) == found.end()) found.push_back(place[j]);
        });
        std::sort(found.begin(), found.end());
        return found;
    };
    const auto follow = [&](size_t first) {
        std::vector<size_t> line{first};
        seen[first] = 1U;
        for (;;) {
            size_t next = ~size_t{0};
            around(line.back(), [&](size_t j) {
                if (next == ~size_t{0} && fork[j] == 0U && seen[j] == 0U) next = j;
            });
            if (next == ~size_t{0}) break;
            seen[next] = 1U;
            line.push_back(next);
        }
        const auto a = forksAt(line.front());
        auto b = forksAt(line.back());
        if (line.size() == 1U && !a.empty()) std::erase(b, a.front());
        Net::Line made;
        if (a.empty()) made.A = net.Places.size(), net.Places.push_back(dot(line.front()));
        else made.A = static_cast<size_t>(a.front()), made.Dots.push_back(net.Places[made.A]);
        for (const size_t i : line) made.Dots.push_back(dot(i));
        if (b.empty()) {
            if (made.Dots.size() < 2U) return;
            made.B = net.Places.size(), net.Places.push_back(made.Dots.back());
        } else made.B = static_cast<size_t>(b.front()), made.Dots.push_back(net.Places[made.B]);
        if (made.A == made.B && made.Dots.size() < 4U) return;
        net.Lines.push_back(std::move(made));
    };
    for (int pass = 0; pass < 2; ++pass)   // from the ends first, then whatever is left: rings
        for (const size_t i : dots) {
            if (fork[i] != 0U || seen[i] != 0U) continue;
            int count = 0;
            around(i, [&](size_t j) { count += fork[j] == 0U ? 1 : 0; });
            if (pass == 1 || count <= 1) follow(i);
        }
    return net;
}
// Polygons cut into triangles: each outline with the holes inside it. Its corners stay the only ones, so what is built
// on the same outlines joins it without a gap.
inline double Turning(const V2 &a, const V2 &b, const V2 &c) { return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]); }
inline bool Encloses(const V2 &a, const V2 &b, const V2 &c, const V2 &p) {
    return Turning(a, b, p) >= -1.0e-9 && Turning(b, c, p) >= -1.0e-9 && Turning(c, a, p) >= -1.0e-9;
}
inline double AreaOf(const std::vector<V2> &loop) {
    double sum = 0.0;
    for (size_t i = 0; i < loop.size(); ++i) {
        const V2 &p = loop[i], &q = loop[(i + 1U) % loop.size()];
        sum += p[0] * q[1] - q[0] * p[1];
    }
    return sum * 0.5;
}
inline void Triangulate(const std::vector<V2> &outline, std::vector<std::vector<V2>> holes, std::vector<std::array<V2, 3>> &out) {
    std::vector<V2> loop = outline;
    const auto right = [](const std::vector<V2> &hole) { return static_cast<size_t>(std::max_element(hole.begin(), hole.end()) - hole.begin()); };
    std::sort(holes.begin(), holes.end(), [&](const auto &a, const auto &b) { return a[right(a)][0] > b[right(b)][0]; });
    for (const auto &hole : holes) {   // each hole is reached by a cut from its right-most corner
        const size_t start = right(hole);
        const V2 m = hole[start];
        double reach = 1.0e30;
        size_t best = ~size_t{0};
        V2 meet{};
        for (size_t i = 0; i < loop.size(); ++i) {
            const V2 &p = loop[i], &q = loop[(i + 1U) % loop.size()];
            if ((p[1] > m[1]) == (q[1] > m[1])) continue;
            const double x = p[0] + (m[1] - p[1]) / (q[1] - p[1]) * (q[0] - p[0]);
            if (x < m[0] - 1.0e-9 || x >= reach) continue;
            reach = x, meet = {x, m[1]}, best = p[0] > q[0] ? i : (i + 1U) % loop.size();
        }
        if (best == ~size_t{0}) continue;
        const V2 seen = loop[best];
        double least = 1.0e30;
        size_t bridge = best;
        for (size_t i = 0; i < loop.size(); ++i) {   // nothing may stand in the cut's way
            const V2 &p = loop[i];
            if (i == best || p[0] < m[0]) continue;
            const bool in = Turning(m, meet, seen) > 0.0 ? Encloses(m, meet, seen, p) : Encloses(m, seen, meet, p);
            if (!in) continue;
            const double slope = std::abs(p[1] - m[1]) / std::max(p[0] - m[0], 1.0e-9);
            if (slope < least && Turning(loop[(i + loop.size() - 1U) % loop.size()], p, loop[(i + 1U) % loop.size()]) <= 0.0) least = slope, bridge = i;
        }
        for (size_t i = 0; i < loop.size(); ++i) {   // of the same corner met twice, the side the cut comes from
            if (loop[i] != loop[bridge]) continue;
            const V2 &before = loop[(i + loop.size() - 1U) % loop.size()], &p = loop[i], &after = loop[(i + 1U) % loop.size()];
            if (Turning(before, p, after) > 0.0 ? Turning(p, m, after) <= 0.0 && Turning(p, before, m) <= 0.0 : Turning(p, m, before) > 0.0 || Turning(p, after, m) > 0.0) {
                bridge = i;
                break;
            }
        }
        std::vector<V2> joined(loop.begin(), loop.begin() + static_cast<std::ptrdiff_t>(bridge) + 1);
        for (size_t i = 0; i <= hole.size(); ++i) joined.push_back(hole[(start + i) % hole.size()]);
        joined.insert(joined.end(), loop.begin() + static_cast<std::ptrdiff_t>(bridge), loop.end());
        loop.swap(joined);
    }
    std::vector<size_t> left(loop.size());
    for (size_t i = 0; i < left.size(); ++i) left[i] = i;
    size_t at = 0U, tried = 0U;
    while (left.size() > 3U) {
        const size_t count = left.size(), i0 = left[(at + count - 1U) % count], i1 = left[at % count], i2 = left[(at + 1U) % count];
        const V2 &a = loop[i0], &b = loop[i1], &c = loop[i2];
        const double turning = Turning(a, b, c);
        bool ear = turning > 1.0e-9;
        for (size_t k = 0; ear && k < count; ++k) {
            const V2 &p = loop[left[k]];
            if (p == a || p == b || p == c || !Encloses(a, b, c, p)) continue;
            if (Turning(loop[left[(k + count - 1U) % count]], p, loop[left[(k + 1U) % count]]) <= 0.0) ear = false;   // (only a corner that turns in can be in the way)
        }
        if (ear || (tried > count && (std::abs(turning) <= 1.0e-9 || tried > 2U * count))) {   // (none is passed over, even in a straight line)
            out.push_back({a, b, c});
            left.erase(left.begin() + static_cast<std::ptrdiff_t>(at % count));
            at = (at % count + count - 1U) % (count - 1U), tried = 0U;
        } else ++at, at %= count, ++tried;
    }
    if (left.size() == 3U) out.push_back({loop[left[0]], loop[left[1]], loop[left[2]]});
}

// A stretch of a picture's cut-out as closed outlines, in texels: solid to the right of each as it runs
struct Cutout {
    std::vector<std::vector<V2>> Loops;
    std::vector<std::array<V2, 3>> Faces;
};
// (eased: how far its texels' corners are rounded off; hardly at all, and its small holes are kept too)
inline Cutout CutoutOf(const Picture &picture, double s0, double s1, double t0, double t1, int times, int eased) {
    const int left = static_cast<int>(std::lround(s0 * times)), top = static_cast<int>(std::lround(t0 * times));
    const int width = static_cast<int>(std::lround(s1 * times)) - left, height = static_cast<int>(std::lround(t1 * times)) - top;
    Cutout made;
    if (width < 1 || height < 1) return made;
    std::vector<uint8_t> solid(static_cast<size_t>(width) * static_cast<size_t>(height));
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const double u = (x + left + 0.5) / times - 0.5, v = (y + top + 0.5) / times - 0.5;
            const int iu = static_cast<int>(std::floor(u)), iv = static_cast<int>(std::floor(v));
            const double fu = u - iu, fv = v - iv;
            const double alpha = (picture.Texel(iu, iv)[3] * (1.0 - fu) + picture.Texel(iu + 1, iv)[3] * fu) * (1.0 - fv) +
                                 (picture.Texel(iu, iv + 1)[3] * (1.0 - fu) + picture.Texel(iu + 1, iv + 1)[3] * fu) * fv;
            solid[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] = alpha > 108.0 ? 1U : 0U;
        }
    const auto is = [&](int x, int y) { return x >= 0 && y >= 0 && x < width && y < height && solid[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] != 0U; };
    struct Side {
        int X0, Y0, X1, Y1;
        bool Used = false;
    };
    std::vector<Side> sides;
    std::unordered_multimap<int64_t, size_t> from;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            if (!is(x, y)) continue;
            const Side round[4] = {{x, y, x + 1, y}, {x + 1, y, x + 1, y + 1}, {x + 1, y + 1, x, y + 1}, {x, y + 1, x, y}};
            static constexpr int kOut[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
            for (size_t k = 0; k < 4U; ++k)
                if (!is(x + kOut[k][0], y + kOut[k][1])) {
                    from.emplace(static_cast<int64_t>(round[k].Y0) * (width + 1) + round[k].X0, sides.size());
                    sides.push_back(round[k]);
                }
        }
    for (size_t start = 0; start < sides.size(); ++start) {
        if (sides[start].Used) continue;
        std::vector<V2> line;
        for (size_t at = start;;) {
            sides[at].Used = true;
            line.push_back({static_cast<double>(sides[at].X0), static_cast<double>(sides[at].Y0)});
            const auto [low, high] = from.equal_range(static_cast<int64_t>(sides[at].Y1) * (width + 1) + sides[at].X1);
            size_t next = ~size_t{0};
            for (auto it = low; it != high; ++it) {
                if (sides[it->second].Used) continue;
                const Side &a = sides[at], &b = sides[it->second];   // where two parts touch at a corner, each keeps to itself
                if (next == ~size_t{0} || (a.X1 - a.X0) * (b.Y1 - b.Y0) - (a.Y1 - a.Y0) * (b.X1 - b.X0) > 0) next = it->second;
            }
            if (next == ~size_t{0}) break;
            at = next;
        }
        const size_t count = line.size();
        if (count < static_cast<size_t>((eased < times ? 3 : 5) * times)) continue;   // a speck, or a pinhole
        const auto pinned = [&](const V2 &p) { return p[0] <= 0.0 || p[1] <= 0.0 || p[0] >= width || p[1] >= height; };
        for (int ease = 0; ease < eased; ++ease) {
            std::vector<V2> next = line;
            for (size_t k = 0; k < count; ++k) {
                if (pinned(line[k])) continue;
                for (size_t c = 0; c < 2U; ++c) next[k][c] = (line[(k + count - 1U) % count][c] + 2.0 * line[k][c] + line[(k + 1U) % count][c]) / 4.0;
            }
            line.swap(next);
        }
        // no more points than its shape needs
        size_t distant = 0U;
        for (size_t k = 0; k < count; ++k)
            if (std::hypot(line[k][0] - line[0][0], line[k][1] - line[0][1]) > std::hypot(line[distant][0] - line[0][0], line[distant][1] - line[0][1])) distant = k;
        std::vector<size_t> stops{0U, distant};
        for (size_t k = 0; k < count; ++k)
            if (pinned(line[k]) != pinned(line[(k + 1U) % count])) stops.push_back(pinned(line[k]) ? k : (k + 1U) % count);
        std::sort(stops.begin(), stops.end());
        stops.erase(std::unique(stops.begin(), stops.end()), stops.end());
        std::vector<bool> keep(count, false);
        std::vector<std::pair<size_t, size_t>> stack;
        for (size_t k = 0; k < stops.size(); ++k) keep[stops[k]] = true, stack.push_back({stops[k], k + 1U < stops.size() ? stops[k + 1U] : stops[0] + count});
        while (!stack.empty()) {
            const auto [a, b] = stack.back();
            stack.pop_back();
            const V2 &p = line[a % count], &q = line[b % count];
            double worst = 0.34 * times;
            size_t at = 0U;
            const double dx = q[0] - p[0], dy = q[1] - p[1], whole = std::max(dx * dx + dy * dy, 1.0e-9);
            for (size_t k = a + 1U; k < b; ++k) {
                const V2 &o = line[k % count];
                const double t = std::clamp(((o[0] - p[0]) * dx + (o[1] - p[1]) * dy) / whole, 0.0, 1.0);
                if (const double off = std::hypot(o[0] - p[0] - t * dx, o[1] - p[1] - t * dy); off > worst) worst = off, at = k;
            }
            if (at == 0U) continue;
            keep[at % count] = true;
            stack.push_back({a, at}), stack.push_back({at, b});
        }
        std::vector<V2> loop;
        for (size_t k = 0; k < count; ++k)
            if (keep[k]) loop.push_back({(line[k][0] + left) / times, (line[k][1] + top) / times});
        for (size_t k = 0; k < loop.size() && loop.size() > 2U;)   // (none along a straight edge)
            if (std::abs(Turning(loop[(k + loop.size() - 1U) % loop.size()], loop[k], loop[(k + 1U) % loop.size()])) < 1.0e-6) loop.erase(loop.begin() + static_cast<std::ptrdiff_t>(k));
            else ++k;
        if (loop.size() > 2U) made.Loops.push_back(std::move(loop));
    }
    std::vector<std::vector<std::vector<V2>>> holes(made.Loops.size());
    std::vector<double> area;
    for (const auto &loop : made.Loops) area.push_back(AreaOf(loop));
    for (size_t h = 0; h < made.Loops.size(); ++h) {
        if (area[h] > 0.0) continue;
        size_t owner = ~size_t{0};
        const V2 p{(made.Loops[h][0][0] + made.Loops[h][1][0]) * 0.5, (made.Loops[h][0][1] + made.Loops[h][1][1]) * 0.5};
        for (size_t o = 0; o < made.Loops.size(); ++o) {
            if (area[o] <= 0.0 || (owner != ~size_t{0} && area[o] > area[owner])) continue;
            bool in = false;
            for (size_t i = 0; i < made.Loops[o].size(); ++i) {
                const V2 &a = made.Loops[o][i], &b = made.Loops[o][(i + 1U) % made.Loops[o].size()];
                if ((a[1] > p[1]) != (b[1] > p[1]) && p[0] < a[0] + (p[1] - a[1]) / (b[1] - a[1]) * (b[0] - a[0])) in = !in;
            }
            if (in) owner = o;
        }
        if (owner != ~size_t{0}) holes[owner].push_back(made.Loops[h]);
    }
    for (size_t o = 0; o < made.Loops.size(); ++o)
        if (area[o] > 0.0) Triangulate(made.Loops[o], holes[o], made.Faces);
    return made;
}

// A picture with only a fence's broken boards left in it, or only what is behind them: that goes on over them wherever it
// is painted above or below
inline Picture LayerOf(const Picture &picture, const Recipe &how, bool boards) {
    Picture made = picture;
    const auto painted = [&](int x, int y) { return y >= 0 && y < picture.Height && picture.Texel(x, y)[3] > 127; };
    for (int y = 0; y < picture.Height; ++y) {
        const double t = (y + 0.5) / picture.Height;
        const std::array<float, 2> *board = nullptr;
        for (const auto &one : how.Boards)
            if (t > one[0] && t < one[1]) board = &one;
        const int above = board == nullptr ? 0 : static_cast<int>(std::lround((*board)[0] * static_cast<float>(picture.Height))) - 1;
        const int below = board == nullptr ? 0 : static_cast<int>(std::lround((*board)[1] * static_cast<float>(picture.Height)));
        for (int x = 0; x < picture.Width; ++x) {
            const double s = (x + 0.5) / picture.Width;
            const bool across = board != nullptr && !(t > 0.5 && s > how.Upright[0] && s < how.Upright[1]);
            const bool kept = boards ? across : !across || painted(x, above) || painted(x, below);
            uint8_t &alpha = made.Rgba[(static_cast<size_t>(y) * static_cast<size_t>(picture.Width) + static_cast<size_t>(x)) * 4U + 3U];
            alpha = kept && alpha > 127U ? 255U : 0U;
        }
    }
    return made;
}

// A sheet's cut-out as a flat plate between its timbers, a repeat of the picture at a time: two faces and the edge
// that joins them, on the same corners. It runs on inside the timbers, so nothing stops short of them.
inline void Plate(const Recipe &how, const Painter &paint, const Picture &picture, double depth) {
    const Sheet &sheet = paint.Front;
    const double w = picture.Width, h = picture.Height;
    const double top = std::max<double>(how.Plate[0], sheet.Low[1]) * h, foot = std::min<double>(how.Plate[1], sheet.High[1]) * h;
    const int times = std::clamp(static_cast<int>(std::lround(384.0 / h)), 2, 5);
    const auto cutOut = [&](const Picture &shape, double half, int eased) {
        const int asPainted = eased < times ? -2 : -1;
        std::optional<Cutout> whole;
        for (int k = static_cast<int>(std::floor(sheet.Low[0] + 1.0e-3)); k < sheet.High[0] - 1.0e-3; ++k) {
            const double from = std::max(sheet.Low[0] - k, 0.0) * w, to = std::min(sheet.High[0] - k, 1.0) * w;
            Cutout part;
            const bool full = from <= 0.0 && to >= w;
            if (!full) part = CutoutOf(shape, from, to, top, foot, times, eased);
            else if (!whole) whole = CutoutOf(shape, 0.0, w, top, foot, times, eased);
            const Cutout &cut = full ? *whole : part;
            const auto knot = [&](const V2 &p, double side, const V2 &st, int grain = -1) {
                const V2 at{p[0] / w + k, p[1] / h};
                return Painter::Knot{sheet.Point(at[0], at[1], depth + side * half), {st[0] / w + k, st[1] / h}, at, 1.0, grain};
            };
            const bool mirrored = Dot(Cross(sheet.U, sheet.V), sheet.N) < 0.0;
            for (const auto &face : cut.Faces)
                for (const double side : {1.0, -1.0})
                    paint.Fan({knot(face[0], side, face[0], asPainted), knot(face[1], side, face[1], asPainted), knot(face[2], side, face[2], asPainted)}, Scale(sheet.N, side), mirrored != (side < 0.0));
            for (const auto &loop : cut.Loops)
                for (size_t i = 0; i < loop.size(); ++i) {
                    const V2 &a = loop[i], &b = loop[(i + 1U) % loop.size()];
                    const double dx = b[0] - a[0], dy = b[1] - a[1], length = std::hypot(dx, dy);
                    if (length < 1.0e-6) continue;
                    const V2 inA{a[0] - dy / length * 0.7, a[1] + dx / length * 0.7}, inB{b[0] - dy / length * 0.7, b[1] + dx / length * 0.7};   // (the paint just inside it)
                    paint.Quad({knot(a, -1.0, inA), knot(b, -1.0, inB), knot(b, 1.0, inB), knot(a, 1.0, inA)}, mirrored);
                }
        }
    };
    paint.Begin();
    if (how.Boards.empty()) return cutOut(picture, how.Plate[2], times);
    cutOut(LayerOf(picture, how, false), how.Plate[2], 1);
    paint.Begin();
    cutOut(LayerOf(picture, how, true), how.Plate[2] + 0.8, 1);
}

// ---- Rope ties -----------------------------------------------------------------------------------
// A squared timber's section: how far a place is from it (less than 0: inside) and the way out
struct Section {
    double Low[2], High[2], Bevel;
    double Away(double a, double b, double (&out)[2]) const {
        // its eight sides; the nearest of them inside, the nearest point outside
        const V2 p[8] = {{Low[0] + Bevel, Low[1]},  {High[0] - Bevel, Low[1]},  {High[0], Low[1] + Bevel}, {High[0], High[1] - Bevel},
                         {High[0] - Bevel, High[1]}, {Low[0] + Bevel, High[1]}, {Low[0], High[1] - Bevel}, {Low[0], Low[1] + Bevel}};
        double inside = -1.0e30, least = 1.0e30;
        double way[2]{}, to[2]{};
        for (size_t i = 0; i < 8U; ++i) {
            const V2 &q = p[i], &r = p[(i + 1U) % 8U];
            const double dx = r[0] - q[0], dy = r[1] - q[1], length = std::max(std::hypot(dx, dy), 1.0e-9);
            const double over = ((a - q[0]) * dy - (b - q[1]) * dx) / length;
            if (over > inside) inside = over, way[0] = dy / length, way[1] = -dx / length;
            const double t = std::clamp(((a - q[0]) * dx + (b - q[1]) * dy) / (length * length), 0.0, 1.0);
            const double x = a - q[0] - t * dx, y = b - q[1] - t * dy, distant = std::hypot(x, y);
            if (distant < least) least = distant, to[0] = x / std::max(distant, 1.0e-9), to[1] = y / std::max(distant, 1.0e-9);
        }
        if (inside <= 0.0 || least < 1.0e-6) {
            out[0] = way[0], out[1] = way[1];
            return std::min(inside, 0.0);
        }
        out[0] = to[0], out[1] = to[1];
        return least;
    }
};
// The turns of one tie where a rung crosses a pole, laid on the wood: x across, y up, z out from the picture's plane.
// Each turn is a closed ring; it starts nearest the rung at one corner and ends furthest at the other, so the turns
// lie side by side on the rung and one above the other on the pole.
inline std::vector<std::vector<V3>> TieTurns(const Section &pole, const Section &rung, double radius, int turns) {
    const double w = pole.High[0], h = rung.High[0], seat = radius * 0.83;
    const auto away = [&](const V3 &p, size_t which, V3 &out) {
        double way[2]{};
        if (which == 0U) {
            const double d = pole.Away(p[0], p[2], way);
            out = {way[0], 0.0, way[1]};
            return d;
        }
        const double d = rung.Away(p[1], p[2], way);
        out = {0.0, way[0], way[1]};
        return d;
    };
    const auto even = [](const std::vector<V3> &p, double step, std::vector<double> *lengths, std::vector<double> *corners) {
        std::vector<double> run{0.0};
        for (size_t i = 0; i < p.size(); ++i) run.push_back(run.back() + Between(p[i], p[(i + 1U) % p.size()]));
        const auto count = static_cast<size_t>(std::max(8L, std::lround(run.back() / step)));
        std::vector<V3> out;
        size_t at = 0U;
        for (size_t i = 0; i < count; ++i) {
            const double t = run.back() * static_cast<double>(i) / static_cast<double>(count);
            while (at + 2U < run.size() && run[at + 1U] <= t) ++at;
            out.push_back(Mix(p[at], p[(at + 1U) % p.size()], (t - run[at]) / std::max(run[at + 1U] - run[at], 1.0e-9)));
            if (lengths != nullptr) lengths->push_back(t);
        }
        if (corners != nullptr) *corners = run;
        return out;
    };
    const double first = w + radius, last = w + radius - 0.76 * (turns - 1);
    V3 axis = Unit({first + last, 2.0 * h, 0.0});
    std::vector<std::vector<V3>> done;
    for (int j = 0; j < turns; ++j) {
        const int other = turns - 1 - j;
        const double front = rung.High[1] + radius, back = pole.Low[1] - radius;
        const auto half = [&](double sx, double sy, int k) {
            const double x = w + radius - 0.76 * k, level = h + radius + 1.94 * radius * k;
            return std::array<V3, 6>{V3{sx * x, sy * h, front}, V3{sx * x, sy * (h + radius), rung.High[1] - 0.4},
                                     V3{sx * (x + w + radius) * 0.5, sy * (level * 0.6 + (h + radius) * 0.4), pole.High[1] + radius},
                                     V3{sx * (w + radius), sy * level, pole.High[1] - 0.9}, V3{sx * (w + radius), sy * level, pole.Low[1] + 0.9},
                                     V3{sx * (w - 0.6), sy * level, back}};
        };
        std::vector<V3> corners;
        const auto put = [&](const std::array<V3, 6> &part, bool turned) {
            for (size_t i = 0; i < 6U; ++i) corners.push_back(part[turned ? 5U - i : i]);
        };
        put(half(1.0, 1.0, j), false), put(half(-1.0, 1.0, j), true), put(half(1.0, -1.0, other), false), put(half(-1.0, -1.0, other), true);
        std::vector<double> lengths, starts;
        std::vector<V3> p = even(corners, 0.24, &lengths, &starts);
        // Where the second diagonal passes over the first, it is lifted by a rope's thickness
        std::vector<double> lift(p.size(), 0.0);
        const double band = 0.61 * (turns - 1) / 2.0 + radius;
        for (size_t i = 0; i < p.size(); ++i) {
            if (lengths[i] < starts[11] - 1.0e-6 || lengths[i] > starts[12] + 1.0e-6) continue;
            const double off = std::abs(p[i][0] * axis[1] + p[i][1] * axis[0]), f = std::clamp((band + 0.62 - std::min(off, std::abs(p[i][0] * axis[1] - p[i][1] * axis[0]))) / 0.62, 0.0, 1.0);
            lift[i] = 1.86 * radius * f * f * (3.0 - 2.0 * f);
        }
        constexpr int kPasses = 30;
        for (int pass = 0; pass < kPasses; ++pass) {
            if (pass < kPasses - 10) {
                std::vector<V3> q = p;
                for (size_t i = 0; i < p.size(); ++i)
                    q[i] = Mix(p[i], Scale(Add(p[(i + 1U) % p.size()], p[(i + p.size() - 1U) % p.size()]), 0.5), 0.30);
                p.swap(q);
            }
            for (size_t i = 0; i < p.size(); ++i) {
                for (const auto &turn : done) {
                    const V3 *nearBy = &turn.front();
                    double least = 1.0e30;
                    for (const V3 &q : turn)
                        if (const double d = Between(p[i], q); d < least) least = d, nearBy = &q;
                    if (least < 1.93 * radius) p[i] = Add(p[i], Add(p[i], *nearBy, -1.0), 0.5 * (1.93 * radius - least) / std::max(least, 1.0e-6));
                }
                V3 out[2];
                double d[2] = {away(p[i], 0U, out[0]), away(p[i], 1U, out[1])};
                size_t nearBy = d[1] < d[0] ? 1U : 0U;
                p[i] = Add(p[i], out[nearBy], -std::max(d[nearBy] - seat - lift[i], 0.0));
                for (int again = 0; again < 2; ++again)
                    for (size_t k = 0; k < 2U; ++k) {
                        const double at = away(p[i], k, out[k]);
                        p[i] = Add(p[i], out[k], std::max(seat - at, 0.0));
                    }
                if (lift[i] <= 0.0) continue;
                d[0] = away(p[i], 0U, out[0]), d[1] = away(p[i], 1U, out[1]);
                nearBy = d[1] < d[0] ? 1U : 0U;
                p[i] = Add(p[i], out[nearBy], std::max(seat + lift[i] - d[nearBy], 0.0));
            }
        }
        done.push_back(std::move(p));
    }
    for (auto &turn : done) {   // fewer points where the rope runs straight
        std::vector<V3> kept{turn.front()};
        const size_t count = turn.size();
        for (size_t i = 0; i < count;) {
            size_t j = i + 2U;
            for (; j <= count; ++j) {
                const V3 &a = turn[i], &b = turn[j % count];
                const V3 along = Unit(Add(b, a, -1.0));
                double worst = 0.0;
                for (size_t k = i + 1U; k < j; ++k) {
                    const V3 v = Add(turn[k], a, -1.0);
                    worst = std::max(worst, Length(Add(v, along, -Dot(v, along))));
                }
                if (worst > 0.075 || Between(a, b) > 2.4) break;
            }
            i = j - 1U;
            if (i < count) kept.push_back(turn[i]);
        }
        turn = std::move(kept);
    }
    return done;
}

// The runs that carry on into one another are cut on the plane halfway between them
struct Run {
    const Sheet *Front = nullptr, *Back = nullptr;
    double Middle = 0.0;
    End Ends[2];
    bool Layered = false;   // both face the same way, one behind the other
    double Length() const { return Front->Across * (Front->High[0] - Front->Low[0]); }
    V3 Foot(int end) const { return Front->Point(end == 0 ? Front->Low[0] : Front->High[0], Front->Low[1], Middle); }
    V3 Outward(int end) const {
        const double sign = end == 0 ? -1.0 : 1.0;
        return Unit({Front->U[0] * sign, 0.0, Front->U[2] * sign});
    }
};
inline void Mitre(std::vector<Run> &runs) {
    for (size_t i = 0; i < runs.size(); ++i)
        for (size_t j = i + 1U; j < runs.size(); ++j) {
            if (runs[i].Length() < 16.0 || runs[j].Length() < 16.0) continue;   // (a short end is only set against the other)
            for (int a = 0; a < 2; ++a)
                for (int b = 0; b < 2; ++b) {
                    if (runs[i].Ends[a].Mitred || runs[j].Ends[b].Mitred) continue;
                    const V3 p = runs[i].Foot(a), q = runs[j].Foot(b);
                    const V3 u = runs[i].Outward(a), w = runs[j].Outward(b);
                    if (Between(p, q) > (Dot(u, w) < -0.95 ? 6.0 : 4.0)) continue;   // (a little further where they are in line)
                    if (Dot(u, w) > 0.2) continue;
                    V3 on = Mix(p, q, 0.5);
                    const V3 normal = Unit(Add(u, w, -1.0));
                    // where their middles cross, seen from above, so that their edges meet too
                    if (const double turn = u[0] * w[2] - u[2] * w[0]; std::abs(turn) > 0.1) {
                        const double reach = ((q[0] - p[0]) * w[2] - (q[2] - p[2]) * w[0]) / turn;
                        if (std::abs(reach) < 4.0) on = Add(p, u, reach);
                    }
                    for (End *end : {&runs[i].Ends[a], &runs[j].Ends[b]}) end->Mitred = true, end->On = on, end->Normal = normal;
                }
        }
}

// How wide a turned timber is painted along it: half its width, in texels, at each texel; then no more places than its
// outline needs
inline std::vector<Stop> Outlined(const Timber &timber, const Picture &picture, double a0, double a1) {
    const int down = timber.Rail ? picture.Width : picture.Height, over = timber.Rail ? picture.Height : picture.Width;
    const double straight = (timber.Low + timber.High) * 0.5 * over, own = (timber.High - timber.Low) * 0.5 * over, reach = timber.Turned[2] * over;
    const auto solid = [&](int a, int c) { return (timber.Rail ? picture.Texel(a, c) : picture.Texel(c, a))[3] > 127; };
    std::vector<V2> all;
    for (int row = static_cast<int>(std::floor(a0 * down)); row <= static_cast<int>(std::floor(a1 * down)); ++row) {
        const double at = std::clamp((row + 0.5) / down, a0, a1), part = at - std::floor(at);
        double half = own;
        if (part >= timber.Turned[0] && part <= timber.Turned[1]) {
            int low = static_cast<int>(std::floor(straight)), high = low;
            if (!solid(row, low)) low = high = solid(row, low - 1) ? low - 1 : solid(row, low + 1) ? low + 1 : low;
            if (solid(row, low)) {
                while (low - 1 >= straight - reach - 0.5 && solid(row, low - 1)) --low;
                while (high + 1 <= straight + reach - 0.5 && solid(row, high + 1)) ++high;
                half = std::max((high - low + 1) * 0.5, 0.75);
            } else if (timber.Round) half = 0.75;   // (a board goes on past a hole in its paint)
        }
        all.push_back({at * down, half});
    }
    if (all.size() < 2U) return {{a0, 1.0, 1.0}, {a1, 1.0, 1.0}};
    std::vector<bool> keep(all.size(), false);
    keep.front() = keep.back() = true;
    std::vector<std::pair<size_t, size_t>> stack{{0U, all.size() - 1U}};
    while (!stack.empty()) {
        const auto [from, to] = stack.back();
        stack.pop_back();
        double worst = 0.62;
        size_t at = 0U;
        for (size_t i = from + 1U; i < to; ++i) {
            const double t = (all[i][0] - all[from][0]) / std::max(all[to][0] - all[from][0], 1.0e-9), off = std::abs(all[i][1] - all[from][1] - t * (all[to][1] - all[from][1]));
            if (off > worst) worst = off, at = i;
        }
        if (at == 0U) continue;
        keep[at] = true;
        stack.push_back({from, at}), stack.push_back({at, to});
    }
    std::vector<Stop> stops;
    for (size_t i = 0; i < all.size(); ++i)
        if (keep[i]) stops.push_back({all[i][0] / down, all[i][1] / own, all[i][1] / own});
    stops.front().At = a0, stops.back().At = a1;
    return stops;
}

inline void Timbers(const Recipe &how, const Run &run, const Carpenter &carpenter, Random &random, const Picture *picture) {
    const Sheet &sheet = *run.Front;
    const std::vector<double> bends[2] = {BothBends(sheet, *run.Back, 0U), BothBends(sheet, *run.Back, 1U)};
    for (const Timber &timber : how.Timbers) {
        const size_t across = timber.Rail ? 1U : 0U, along = 1U - across;
        const double size = timber.Rail ? sheet.Down : sheet.Across, length = timber.Rail ? sheet.Across : sheet.Down;
        const bool whole = timber.From <= 0.0F && timber.To >= 1.0F;
        const double reference = how.Make == Kind::Timbers || how.Make == Kind::Plate ? run.Middle : 0.0;
        const double round = timber.In == timber.Out ? (timber.High - timber.Low) * 0.5 * size : 0.0;   // as deep as it is wide
        for (int k = static_cast<int>(std::floor(sheet.Low[across] - 0.5)); k <= static_cast<int>(std::ceil(sheet.High[across])); ++k) {
            const double wide = timber.High - timber.Low, own = k + (timber.Low + timber.High) * 0.5;
            const double low = std::max<double>(k + timber.Low, sheet.Low[across]), high = std::min<double>(k + timber.High, sheet.High[across]);
            if (high - low < (timber.Round ? 0.55 : 0.2) * wide || (timber.Round && (own < sheet.Low[across] || own > sheet.High[across]))) continue;
            const double middle = timber.Round ? own : (low + high) * 0.5;   // (a squared one the panel's edge cuts goes on as far as that)
            if (timber.Rail && (middle < how.Top || middle > how.Foot)) continue;
            std::vector<V2> spans = sheet.Spans(timber.Rail, middle);
            if (!whole) {
                std::vector<V2> cut;
                for (const V2 &span : spans)
                    for (int n = static_cast<int>(std::floor(span[0])) - 1; n <= static_cast<int>(std::floor(span[1])); ++n)
                        if (const V2 part{std::max<double>(span[0], n + timber.From), std::min<double>(span[1], n + timber.To)}; part[1] > part[0]) cut.push_back(part);
                spans.swap(cut);
            }
            for (const V2 &span : spans) {
                if ((span[1] - span[0]) * length < 1.2) continue;
                std::vector<double> cuts{span[0], span[1]};
                if (timber.Butt >= 0.0F)
                    for (int n = static_cast<int>(std::floor(span[0])); n <= static_cast<int>(std::ceil(span[1])); ++n)
                        if (n + timber.Butt > span[0] + 0.12 && n + timber.Butt < span[1] - 0.12) cuts.push_back(n + timber.Butt);
                std::sort(cuts.begin(), cuts.end());
                End from;
                const auto lean = [&] { return V2{(random.Next() * 2.0 - 1.0) * how.Lean, (random.Next() * 2.0 - 1.0) * how.Lean}; };
                if (timber.Rail && span[0] < sheet.Low[0] + 0.03) from = run.Ends[0];
                if (timber.Rail && !from.Mitred && !timber.Round) from.Lean = lean();
                for (size_t i = 0; i + 1U < cuts.size(); ++i) {
                    End to;
                    if (timber.Rail && i + 2U == cuts.size() && span[1] > sheet.High[0] - 0.03) to = run.Ends[1];
                    if (timber.Rail && !to.Mitred && !timber.Round) to.Lean = lean();
                    const double a0 = cuts[i], a1 = cuts[i + 1U];
                    std::vector<double> at{a0, a1};
                    if (timber.Plain[1] > timber.Plain[0]) {   // where the picture turns back
                        const double turn = timber.Plain[1] - timber.Plain[0];
                        for (double x = timber.Plain[0] + turn * std::ceil((a0 - timber.Plain[0]) / turn); x < a1; x += turn)
                            if (x > a0 + 0.01 && x < a1 - 0.01) at.push_back(x);
                    }
                    for (const double x : bends[along])   // where the ground under it, or the wall behind it, bends
                        if (x > a0 + 0.02 && x < a1 - 0.02 && std::none_of(at.begin(), at.end(), [&](double y) { return std::abs(x - y) < 0.02; })) at.push_back(x);
                    std::sort(at.begin(), at.end());
                    std::vector<Stop> stops;
                    for (const double x : at) stops.push_back({x, 1.0, 1.0});
                    if (timber.Tip > 0.0F && a0 < std::floor(a0) + timber.From + 0.035 && a1 - a0 > 1.2 * timber.Tip) {
                        stops.front().Wide = 0.16, stops.front().Deep = 0.3;
                        stops.insert(stops.begin() + 1, {a0 + timber.Tip, 1.0, 1.0});
                    }
                    if (!timber.Head.empty() && a0 < std::floor(a0) + timber.From + 0.035 && a1 - a0 > timber.Head.back()[0] + 0.005) {
                        stops.erase(stops.begin());
                        std::erase_if(stops, [&](const Stop &stop) { return stop.At < a0 + timber.Head.back()[0] + 0.005; });
                        for (size_t h = timber.Head.size(); h-- > 0U;) stops.insert(stops.begin(), {a0 + timber.Head[h][0], timber.Head[h][1], timber.Head[h][2]});
                    }
                    const End ends[2] = {from, to};
                    if (timber.Turned[1] > timber.Turned[0] && picture != nullptr && picture->Valid()) {
                        stops = Outlined(timber, *picture, a0, a1);
                        for (const double x : bends[along])
                            for (size_t n = 0; n + 1U < stops.size(); ++n) {
                                if (x <= stops[n].At + 0.004 || x >= stops[n + 1U].At - 0.004) continue;
                                const double t = (x - stops[n].At) / (stops[n + 1U].At - stops[n].At), wide = stops[n].Wide + (stops[n + 1U].Wide - stops[n].Wide) * t;
                                stops.insert(stops.begin() + static_cast<std::ptrdiff_t>(n) + 1, {x, wide, wide});
                                break;
                            }
                    }
                    if (timber.Ragged && !timber.Rail && picture != nullptr && picture->Valid())
                        carpenter.Ragged(low, high, a0, a1, reference + timber.In, reference + timber.Out, timber.Bevel, bends[1], *picture, random);
                    else if (timber.Round)
                        carpenter.Rod(timber.Rail, stops, low, high, reference + timber.In - round, reference + timber.Out + round, wide * size > 5.0 ? 8 : wide * size > 1.5 ? 6 : 5);
                    else carpenter.Bar(timber.Rail, stops, low, high, reference + timber.In, reference + timber.Out, timber.Bevel, ends, timber.Plain, timber.Flush);
                    from = {};
                    from.Lean = to.Lean;
                }
            }
        }
    }
}

// A tie at each joint of a lashed ladder: poles, then rungs, in its recipe
inline void Ties(const Recipe &how, const Run &run, const Painter &paint) {
    constexpr double kRadius = 0.29;
    constexpr int kTurns = 3;
    const Sheet &sheet = *run.Front;
    const Timber &firstPole = how.Timbers[0], &firstRung = how.Timbers[2];
    // the rope painted at the first joint: a strip along it, which all of it is drawn with
    const V2 strip{(firstPole.Low + firstPole.High) * 0.5 - 0.0445, (firstRung.Low + firstRung.High) * 0.5 + 0.042};
    const auto section = [&](const Timber &timber, double size) {
        const double half = (timber.High - timber.Low) * 0.5 * size;
        return Section{{-half, timber.In}, {half, timber.Out}, std::min<double>(timber.Bevel, half * 0.6)};
    };
    const auto turns = TieTurns(section(firstPole, sheet.Across), section(firstRung, sheet.Down), kRadius, kTurns);
    for (size_t r = 2U; r < how.Timbers.size(); ++r)
        for (int k = static_cast<int>(std::floor(sheet.Low[1])); k <= static_cast<int>(std::ceil(sheet.High[1])); ++k)
            for (size_t p = 0; p < 2U; ++p)
                for (int m = static_cast<int>(std::floor(sheet.Low[0])); m <= static_cast<int>(std::floor(sheet.High[0])); ++m) {
                    const double s = m + (how.Timbers[p].Low + how.Timbers[p].High) * 0.5, t = k + (how.Timbers[r].Low + how.Timbers[r].High) * 0.5;
                    const double half = (how.Timbers[r].High - how.Timbers[r].Low) * 0.5;
                    if (!sheet.Covers(s, t) || t - half * 0.1 < sheet.Low[1] || t + half * 0.1 > sheet.High[1]) continue;
                    for (const auto &turn : turns) {
                        std::vector<StrandPoint> rope;
                        double whole = 0.0;
                        for (size_t i = 0; i < turn.size(); ++i) {
                            const V2 st{s + turn[i][0] / sheet.Across, t - turn[i][1] / sheet.Down};
                            rope.push_back({sheet.Point(st[0], st[1], turn[i][2]), kRadius, st, 1.01 * (i % 2U != 0U ? 0.95 : 0.84)});
                            whole += Between(turn[i], turn[(i + 1U) % turn.size()]);
                        }
                        Strand(paint, rope, 5, true, sheet.N, [&](size_t, double angle, double length) {
                            double f = std::fmod(length / whole * 4.0, 2.0);
                            f = f < 1.0 ? f : 2.0 - f;
                            return V2{strip[0] + 0.0058 * std::cos(angle) + 0.090 * f, strip[1] + 0.0055 * std::cos(angle) - 0.094 * f};
                        });
                    }
                }
}

// The Temple of Time's railing: bars with spear heads, a turned post in each repeat, two rails, curled brackets and a
// base, at their places in the picture (in sixty-fourths of it)
inline void Railing(const Run &run, const Painter &paint) {
    const Sheet &sheet = *run.Front;
    constexpr double q = 1.0 / 64.0;
    const double middle = run.Middle, px = sheet.Across * q;
    std::vector<V3> welds;
    const Carpenter carpenter{paint, 64.0, 64.0, &welds};
    const End ends[2] = {};
    const float plain[2] = {0.0F, 0.0F};
    const auto turned = [&](double s, const std::vector<V2> &profile, double radius, int sides) {
        std::vector<StrandPoint> points;
        std::vector<V2> at;
        for (const V2 &p : profile) {
            const V2 st{s, p[0] * q};
            at.push_back(st);
            points.push_back({sheet.Point(st[0], st[1], middle), radius * p[1], st, 1.0});
        }
        const double side = Dot(Cross(Unit(Add(points[1].P, points[0].P, -1.0)), sheet.N), sheet.U) > 0.0 ? 1.0 : -1.0;
        Strand(paint, points, sides, false, sheet.N, [&](size_t i, double angle, double) {
            return V2{at[i][0] + side * 0.62 * points[i].Radius * std::cos(angle) / sheet.Across, at[i][1]};
        });
    };
    const std::vector<double> bends[2] = {BothBends(sheet, *run.Back, 0U), BothBends(sheet, *run.Back, 1U)};
    const auto bar = [&](bool rail, double a0, double a1, double c0, double c1, double half, double bevel) {
        for (const V2 &span : sheet.Spans(rail, (c0 + c1) * 0.5)) {
            const double from = std::max(span[0], a0), to = std::min(span[1], a1);
            if (to - from <= 0.03) continue;
            std::vector<Stop> stops{{from}};
            for (const double x : bends[rail ? 0U : 1U])
                if (x > from + 0.02 && x < to - 0.02) stops.push_back({x});
            stops.push_back({to});
            carpenter.Bar(rail, stops, c0, c1, middle - half, middle + half, bevel, ends, plain);
        }
    };
    bar(true, -1.0e6, 1.0e6, 60.0 * q, 64.0 * q, 3.2, 0.6);
    for (int k = static_cast<int>(std::floor(sheet.Low[0])); k <= static_cast<int>(std::ceil(sheet.High[0])); ++k)
        for (const double y : {14.0, 54.0}) bar(true, k - 26.0 * q, k + 26.0 * q, (y - 1.05) * q, (y + 1.05) * q, 1.5, 0.4);
    for (int k = static_cast<int>(std::floor(sheet.Low[0] + 0.02)); k < static_cast<int>(std::ceil(sheet.High[0] - 0.02)); ++k) {
        const auto here = [&](double x, double y) { return sheet.Covers(k + x * q, y * q, 0.03); };
        for (const double x : {5.5, 15.5, 48.5, 58.5})
            if (here(x, 34.0))
                turned(k + x * q, {{61, 1}, {12.6, 1}, {11.4, 1.25}, {10, 1.0}, {9.4, 0.45}, {8.6, 0.8}, {7, 1.15}, {5, 0.75}, {2, 0.12}}, 1.45 * px, 6);
        if (!here(32.0, 34.0)) continue;
        turned(k + 32.0 * q, {{61, 1}, {14.5, 1}, {13.6, 0.7}, {12.4, 0.55}, {11.4, 1.05}, {10, 0.95}, {9.2, 0.55}, {8.2, 1.0}, {7, 1.05}, {5.6, 0.3}}, 2.0 * px, 8);
        for (const double x : {25.0, 39.0})
            if (here(x, 34.0)) bar(false, 14.0 * q, 54.0 * q, k + (x - 1.0) * q, k + (x + 1.0) * q, 1.3, 0.4);
        for (const double y : {23.2, 37.2, 51.2})
            for (const double s : {-1.0, 1.0}) {
                if (!here(32.0 + s * 7.0, y)) continue;
                std::vector<StrandPoint> curl;
                for (const V2 &p : {V2{7.0, -3.4}, V2{6.2, -1.5}, V2{4.6, -0.2}, V2{2.0, 0.0}}) {
                    const V2 st{k + (32.0 + s * p[0]) * q, (y + p[1]) * q};
                    curl.push_back({sheet.Point(st[0], st[1], middle), 0.95 * px, st, 1.0});
                }
                Strand(paint, curl, 5, false, sheet.N, [&](size_t, double angle, double length) {
                    return V2{(4.7 + 1.7 * (0.5 + 0.5 * std::cos(angle))) * q, (26.0 + 8.0 * std::fmod(length / 40.0, 1.0)) * q};
                });
            }
    }
}

// Barbed wire: a post in each repeat, its wires stapled along them and wound round them, barbs where they are painted
inline void Wire(const Recipe &how, const Run &run, const Painter &paint, Group &group, Random &random) {
    static constexpr double kWire = 0.42, kPost = 3.0;
    static const std::vector<V2> kLines[3] = {
        {{0, 0.657}, {0.1, 0.65}, {0.17, 0.634}, {0.27, 0.668}, {0.33, 0.64}, {0.40, 0.62}, {0.60, 0.62}, {0.7, 0.635}, {0.8, 0.64}, {0.9, 0.655}, {1, 0.657}},
        {{0, 0.80}, {0.1, 0.79}, {0.2, 0.755}, {0.25, 0.737}, {0.40, 0.745}, {0.60, 0.745}, {0.7, 0.74}, {0.75, 0.76}, {0.85, 0.79}, {1, 0.80}},
        {{0, 0.90}, {0.1, 0.90}, {0.2, 0.87}, {0.3, 0.87}, {0.40, 0.885}, {0.60, 0.885}, {0.65, 0.87}, {0.72, 0.85}, {0.8, 0.86}, {0.9, 0.885}, {1, 0.90}}};
    static const std::vector<double> kBarbs[3] = {{0.17, 0.30, 0.75, 0.90}, {0.08, 0.22, 0.31, 0.70, 0.88}, {0.05, 0.2, 0.72, 0.86}};
    const Sheet &sheet = *run.Front;
    std::vector<V3> welds;
    Painter posts = paint, wires = paint;
    posts.Out = &group.Solid, wires.Out = &group.Fine, wires.Parts = &group.FineParts;
    const Carpenter carpenter{posts, 64.0, 128.0, &welds};
    const End ends[2] = {};
    const V3 u = Unit(sheet.U), v = Unit(sheet.V);
    const size_t count = how.Wires.empty() ? 3U : how.Wires.size();
    const auto like = [](size_t line) { return line < 3U ? line : size_t{1}; };   // (a fourth hangs as the second does)
    const auto hangs = [&](size_t line, double s) {
        const std::vector<V2> &points = kLines[like(line)];
        size_t i = 1U;
        while (i + 1U < points.size() && points[i][0] < s) ++i;
        return points[i - 1U][1] + (points[i][1] - points[i - 1U][1]) * std::clamp((s - points[i - 1U][0]) / (points[i][0] - points[i - 1U][0]), 0.0, 1.0);
    };
    const auto height = [&](size_t line, double s) { return hangs(line, s) + (how.Wires.empty() ? 0.0 : how.Wires[line] - hangs(line, 0.5)); };
    const double raised = hangs(0U, 0.5) - height(0U, 0.5);   // how much higher up its picture all of it is
    const auto metal = [&](size_t, double angle, double length) {
        return V2{0.43 + 0.14 * (0.5 + 0.5 * std::cos(angle)), 0.622 - raised + 0.012 * std::fmod(length / 40.0, 1.0)};
    };
    for (int k = static_cast<int>(std::lround(sheet.Low[0])); k < static_cast<int>(std::lround(sheet.High[0])); ++k) {
        const size_t before = group.Solid.size();
        const double top = 0.512 - raised + random.In(-0.006, 0.006);
        const float plain[2] = {0.0F, 0.0F};
        const auto span = sheet.Spans(false, k + 0.5);
        carpenter.Bar(false, {{top}, {span.empty() ? 1.0 : std::max(span.back()[1], 0.98)}}, k + 0.40, k + 0.60, run.Middle - kPost, run.Middle + kPost, 2.0, ends, plain);
        for (size_t i = before; i < group.Solid.size(); ++i) group.Solid[i].St[1] = std::max(group.Solid[i].St[1], static_cast<float>(0.531 - raised));   // (on wood, all of it)
        for (size_t line = 0; line < count; ++line) {
            const double phase = random.In(0.0, 6.0);
            const auto sway = [&](double s) {
                const double free = std::min({s, std::abs(1.0 - s), std::abs(s - 0.4), std::abs(s - 0.6)}) * 6.0;
                return 1.1 * std::sin(9.0 * s + phase) * std::sin(std::numbers::pi * std::clamp(free, 0.0, 0.5));
            };
            const auto at = [&](double s) { return sheet.Point(k + s, height(line, s), run.Middle + sway(s)); };
            for (const V2 &part : {V2{0.0, 0.40}, V2{0.60, 1.0}}) {
                if (std::min(part[1], sheet.High[0] - k) - std::max(part[0], sheet.Low[0] - k) < 0.1) continue;   // (the fence ends at this post)
                std::vector<StrandPoint> points;
                for (int i = 0; i < 7; ++i) {
                    const double s = part[0] + (part[1] - part[0]) * i / 6.0;
                    points.push_back({at(s), kWire, {k + s, height(line, s)}, i % 2 != 0 ? 0.9 : 0.5});
                }
                Strand(wires, points, 3, false, sheet.N, metal);
                for (const double s : kBarbs[like(line)]) {
                    if (s < part[0] || s > part[1]) continue;
                    const double angle = random.In(0.0, 3.14);
                    const V3 c = at(s);
                    for (const int turn : {0, 1}) {
                        const V3 way = Unit(Add(Add(Scale(v, std::cos(angle + turn * 1.57)), sheet.N, std::sin(angle + turn * 1.57)), u, turn != 0 ? 0.45 : -0.45));
                        const V2 over{k + s, height(line, s)};
                        Strand(wires, {{Add(c, way, -2.1), 0.07, over, 1.1}, {c, kWire * 1.25, over, 0.55}, {Add(c, way, 2.1), 0.07, over, 1.1}}, 3, false, sheet.N, metal);
                    }
                }
            }
            // its turns round the post
            const double w = 0.1 * sheet.Across + kWire * 0.7, h = kPost + kWire * 0.7, b = 2.17, t = height(line, 0.5);
            const V2 round[8] = {{w - b, h}, {w, h - b}, {w, -h + b}, {w - b, -h}, {-w + b, -h}, {-w, -h + b}, {-w, h - b}, {-w + b, h}};
            std::vector<StrandPoint> ring;
            for (size_t i = 0; i < 8U; ++i)
                ring.push_back({Add(Add(sheet.Point(k + 0.5, t + (i % 2U != 0U ? 0.007 : -0.004), run.Middle), u, round[i][0]), sheet.N, round[i][1]), kWire * 1.15,
                                {k + 0.5 + round[i][0] / sheet.Across, t}, i % 2U != 0U ? 0.75 : 0.95});
            Strand(wires, ring, 4, true, sheet.N, metal);
        }
    }
}
} // namespace Detail

// The scenery among these triangles (one texture's), made solid as its recipe says. picture: for what is traced.
inline Result Build(const std::vector<Triangle> &given, const Recipe &how, const Picture *picture = nullptr) {
    using namespace Detail;
    Result result;
    const Whole whole = Uncut(given, how.Top < -1.0e5F && how.Foot > 1.0e5F);
    const std::vector<Triangle> &flat = whole.Flat;
    if (how.Make == Kind::Plate && (picture == nullptr || !picture->Valid())) return result;
    const std::vector<Sheet> sheets = Sheets(flat, how.Top, how.Foot, how.Make == Kind::Railing ? 0.86 : 0.96, whole.Bits);
    std::vector<bool> replaced(flat.size(), false), distant(flat.size(), false);
    std::vector<const Sheet *> pieces;
    for (const Sheet &sheet : sheets) {
        const bool large = sheet.High[0] - sheet.Low[0] >= how.LeastAcross && sheet.High[1] - sheet.Low[1] >= how.LeastDown;
        if (large && sheet.Across > 1.0 && sheet.Down > 1.0) pieces.push_back(&sheet);
    }
    // Whether two sides are one over the other for most of the larger (a triangle of either may be missing: its picture is
    // elsewhere)
    const auto over = [&](const Sheet &one, const Sheet &two) {
        for (const V3 &way : {Unit(one.U), Unit(one.V)}) {
            double low[2] = {1.0e9, 1.0e9}, high[2] = {-1.0e9, -1.0e9};
            for (const size_t k : {size_t{0}, size_t{1}})
                for (const Sheet::Face &face : (k == 0U ? one : two).Faces)
                    for (const V3 &p : face.P) low[k] = std::min(low[k], Dot(p, way)), high[k] = std::max(high[k], Dot(p, way));
            if (std::min(high[0], high[1]) - std::max(low[0], low[1]) < 0.75 * std::max(high[0] - low[0], high[1] - low[1])) return false;
        }
        return true;
    };
    std::vector<Run> runs;
    std::vector<bool> used(pieces.size(), false);
    for (size_t i = 0; i < pieces.size(); ++i) {   // the side that faces one way with the one behind it that faces the other
        if (used[i]) continue;
        used[i] = true;
        Run run{pieces[i], pieces[i], 0.0, {}};
        for (size_t j = i + 1U; j < pieces.size(); ++j) {
            if (used[j]) continue;
            const V3 apart = Add(pieces[j]->Middle(), pieces[i]->Middle(), -1.0);
            const double turned = Dot(pieces[j]->N, pieces[i]->N), depth = Dot(apart, pieces[i]->N);
            if (std::abs(turned) < 0.9 || std::abs(depth) > 11.0) continue;
            // (a ladder's second layer a little behind its first and facing the same way, for a look of thickness: its back)
            const bool layered = how.Make != Kind::Timbers && turned > 0.0 && std::abs(depth) > 0.6 && std::abs(depth) < 5.0;
            if (Length(Add(apart, pieces[i]->N, -depth)) > 6.0 && ((turned > 0.0 && !layered) || !over(*pieces[i], *pieces[j]))) continue;
            if (layered && run.Back == run.Front) {
                used[j] = true;
                (depth > 0.0 ? run.Front : run.Back) = pieces[j];
                run.Layered = true;
                continue;
            }
            if (turned > 0.0 ? std::abs(depth) > 0.6 : run.Back != run.Front && !run.Layered) continue;
            used[j] = true;
            if (turned < 0.0) run.Layered = false;
            if (turned < 0.0) run.Back = pieces[j];
        }
        // a ladder is climbed from its lighter side
        if (how.Make != Kind::Timbers && !run.Layered && run.Back->Light() > run.Front->Light() * 1.05) std::swap(run.Front, run.Back);
        run.Middle = Dot(Add(run.Back->Middle(), run.Front->Middle(), -1.0), run.Front->N) * 0.5;
        runs.push_back(run);
    }
    if (how.Make == Kind::Timbers) Mitre(runs);
    double back = how.Make == Kind::Timbers ? -3.0 : -4.0, front = 3.0;
    for (const Timber &timber : how.Timbers) back = std::min<double>(back, timber.In), front = std::max<double>(front, timber.Out);
    // Whether a corner of a flat piece is where a run is built
    const auto inside = [&](const Run &run, const Corner &corner) {
        const Sheet &sheet = *run.Front;
        const double depth = Dot(Add(At(corner), sheet.Point(sheet.Low[0], sheet.Low[1], 0.0), -1.0), sheet.N);
        const V2 st = sheet.St(At(corner));
        const double slackS = 4.0 / sheet.Across, slackT = 4.0 / sheet.Down;
        return depth > back - 4.0 && depth < front + 4.0 && st[0] > sheet.Low[0] - slackS && st[0] < sheet.High[0] + slackS && st[1] > sheet.Low[1] - slackT &&
               st[1] < sheet.High[1] + slackT;
    };
    if (how.Make == Kind::Ladder || how.Make == Kind::TiedLadder) {   // a piece of a ladder's second layer by itself is part of the ladder
        std::vector<bool> part(runs.size(), false);
        const auto size = [](const Run &run) { return static_cast<double>(run.Front->High[1] - run.Front->Low[1]) * run.Front->Down; };
        for (size_t i = 0; i < runs.size(); ++i)
            for (size_t j = 0; j < runs.size() && !part[i]; ++j) {
                if (i == j || part[j] || size(runs[j]) < 1.5 * size(runs[i])) continue;
                part[i] = true;
                for (const Sheet *side : {runs[i].Front, runs[i].Back})
                    for (const Sheet::Face &face : side->Faces) {
                        for (const Corner &corner : flat[face.Number]) part[i] = part[i] && inside(runs[j], corner);
                        part[i] = part[i] && runs[j].Front->Behind(Scale(Add(Add(face.P[0], face.P[1]), face.P[2]), 1.0 / 3.0));
                    }
            }
        size_t kept = 0U;
        for (size_t i = 0; i < runs.size(); ++i)
            if (!part[i]) runs[kept++] = runs[i];
        runs.resize(kept);
    }
    std::vector<V3> welds;
    const Solids kept{picture};
    for (size_t i = 0; i < runs.size(); ++i) {
        const Run &run = runs[i];
        Group group;
        Random random{0x2545F491U + static_cast<uint32_t>(i) * 7919U};
        const Painter paint{*run.Front, *run.Back, how.Shade, &group.Solid, kept, &group.Parts};
        const double across = picture != nullptr && picture->Valid() ? picture->Width : 64.0, down = picture != nullptr && picture->Valid() ? picture->Height : 64.0;
        if (how.Make == Kind::Railing) Railing(run, paint);
        else if (how.Make == Kind::Wire) Wire(how, run, paint, group, random);
        else if (how.Make == Kind::Plate) {
            Timbers(how, run, Carpenter{paint, across, down, &welds}, random, picture);
            Plate(how, paint, *picture, run.Middle);
        }
        else Timbers(how, run, Carpenter{paint, across, down, &welds}, random, picture);
        if (how.Make == Kind::TiedLadder) {
            Painter rope = paint;
            rope.Out = &group.Fine, rope.Parts = &group.FineParts;
            Ties(how, run, rope);
        }
        if (group.Solid.empty()) continue;
        // What it stands in for: every flat piece of the same picture within it
        for (size_t f = 0; f < flat.size() && !how.Alone; ++f) {
            if (replaced[f] || distant[f]) continue;
            bool within = true;
            for (const Corner &corner : flat[f])
                within = within && corner.St[1] >= how.Top - 0.02F && corner.St[1] <= how.Foot + 0.02F && inside(run, corner);
            if (!within) continue;
            if (how.Make == Kind::Wire) distant[f] = true, group.Far.push_back(f);
            else replaced[f] = true;
        }
        for (const Sheet *side : {run.Front, run.Back})   // (a bent one may leave its frame)
            for (const Sheet::Face &face : side->Faces)
                if (how.Make != Kind::Wire) replaced[face.Number] = true;
                else if (!distant[face.Number]) distant[face.Number] = true, group.Far.push_back(face.Number);
        result.Groups.push_back(std::move(group));
    }
    for (size_t f = 0; f < flat.size(); ++f)
        if (replaced[f]) result.Replaced.push_back(f);
    // (in the given triangles' numbers)
    if (!whole.From.empty()) {
        const auto numbered = [&](std::vector<size_t> &list) {
            std::vector<size_t> all;
            for (const size_t f : list) all.insert(all.end(), whole.From[f].begin(), whole.From[f].end());
            list = std::move(all);
        };
        numbered(result.Replaced);
        for (Group &group : result.Groups) numbered(group.Far);
    }
    return result;
}

} // namespace Oot3dVrSolid
