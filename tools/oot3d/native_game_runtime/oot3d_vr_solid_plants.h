#pragma once
// Vines, ivy and roots the game draws as see-through cards, grown solid: the strands of the card's own cut-out as
// one joined network of round stems, held by the walls and ceilings around it, with a leaf on a stem wherever one
// is painted. Leaves and bark wear a sheet of their own, painted in the picture's colours, and the card's vertex colours.

#include "oot3d_vr_solid_scenery.h"

#include <map>
#include <memory>

namespace Oot3dVrSolid {

using Surface = std::array<std::array<float, 3>, 3>;   // a triangle of the room's own solid scenery

enum class LeafShape : uint8_t { Ivy, SmallIvy, Oval, Heart, Star };
// A small plant that stands in the ground, as its picture shows it; texels
struct Standing {
    std::vector<std::array<float, 3>> Stem;     // from the ground up: where, and its radius
    std::vector<std::array<float, 5>> Leaves;   // where each starts, where its tip is, its width
    int Kind = 1;                               // its part of Plant::Ground, from 1
};

// A stem as it is painted on a picture without a cut-out: its radius, and from point to point; texels
struct PaintedStem {
    float Radius = 0.7F;
    std::vector<std::array<float, 2>> Along;
};

struct Plant {
    uint64_t Texture = 0U;
    bool Climbs = false;           // lies on a wall, the card behind it; else it hangs
    double Green = 1.3;            // green for its red above this is leaf, below it stem; above 90 it has no leaves
    LeafShape Shape = LeafShape::Ivy;
    double LeafSize = 2.0, Extra = 0.25;        // for its painted size; how many leaves have a second beside them
    double Stem = 0.85, Least = 0.3, Most = 0.9;   // a stem's radius for its painted one, and its limits
    int Sides = 4;
    double Ease = 1.5;                          // how much its bends are evened out
    double Step = 5.0, Shoot = 7.0;             // texels from point to point; a side shoot shorter than this is a leaf
    double Apart = 4.0, Smallest = 1.4, Largest = 1.0e8;   // texels between leaves; and the smallest leaf's radius, and the largest's
    double Sway = 2.2, Reach = 60.0;            // units off the card's plane; and to what an upper end is held by
    bool FreeEnds = false;
    double Carry = 1.0e8;                       // an end is carried no farther than this to what holds it
    double Links = 0.0;                         // a joint shorter than this between two strands is a leaf across them
    double Droop = 0.55, Spread = 0.35;
    double Light = 1.0;                         // of its leaves, for the painted ones' average
    double Bark = 1.6;                          // its stems' colour comes from what is no greener than this
    double PackGreen = 0.0;                     // what tells its leaves from its stems in a texture pack's picture, if not Green
    std::vector<std::array<float, 4>> Where;    // the part of the picture that is this plant: s, s, t, t
    double Dark = 1.0;                          // its stems, for the lighter half of the painted ones
    std::vector<std::array<float, 5>> Painted;  // or every leaf of its picture, each grown where it is painted:
                                                // where it starts, where its tip is, its width; texels
    std::vector<std::array<float, 4>> Ground;   // the part of the picture that stands in the ground: s, s, t, t; and
    std::vector<Standing> Stands;               // the plants there
    std::vector<PaintedStem> Strands;           // painted on the wall itself: every stem of it. The wall is what holds it.
    double Fills = 0.0;                         // texels between the leaves added where only a texture pack's picture has them
    double Beside = 0.4;                        // a strand nearer than this part of the way to what is solid holds a loose one
    bool InSolid = false;                       // its cards run into a trunk: an end in there is held
    bool Front = false;                         // it hangs before something as thin as a board fence: all of it on the side its card faces
    std::shared_ptr<const Plant> Packed;        // what grows instead where a texture pack paints another plant there
};

inline std::vector<Standing> ForestUndergrowth() {
    std::vector<Standing> list{
        {{{14.0F, 216.0F, 0.5F}, {13.2F, 208.0F, 0.5F}, {12.6F, 199.0F, 0.45F}, {13.6F, 191.0F, 0.35F}},
         {{13.4F, 192.5F, 7.0F, 190.0F, 3.2F}, {14.0F, 192.0F, 20.0F, 190.3F, 3.2F}, {13.0F, 196.0F, 17.0F, 194.0F, 3.0F},
          {12.5F, 199.5F, 6.0F, 198.5F, 3.0F}, {13.0F, 200.0F, 20.0F, 200.5F, 3.0F}, {12.5F, 202.0F, 7.0F, 203.5F, 3.2F}}},
        {{{35.5F, 216.0F, 0.5F}, {35.5F, 204.0F, 0.5F}, {35.5F, 195.0F, 0.45F}, {35.5F, 186.0F, 0.35F}},
         {{35.5F, 187.0F, 29.0F, 185.5F, 3.0F}, {35.5F, 187.0F, 41.0F, 183.3F, 3.2F}, {36.0F, 189.0F, 39.8F, 191.2F, 3.2F},
          {35.0F, 197.0F, 31.0F, 193.0F, 3.4F}, {35.5F, 199.5F, 41.8F, 199.0F, 3.2F}, {35.0F, 199.5F, 27.0F, 201.2F, 2.8F}}},
        {{{79.5F, 216.0F, 0.5F}, {79.8F, 206.0F, 0.5F}, {80.5F, 199.0F, 0.45F}, {82.2F, 191.5F, 0.35F}},
         {{82.0F, 191.5F, 77.0F, 188.5F, 3.0F}, {82.4F, 191.0F, 87.5F, 184.3F, 3.6F}, {82.4F, 191.8F, 91.0F, 191.5F, 2.9F},
          {80.5F, 199.0F, 74.0F, 195.5F, 3.2F}, {80.8F, 199.0F, 88.0F, 199.8F, 2.9F}, {80.0F, 200.5F, 75.0F, 203.8F, 3.6F}}},
        {{{19.5F, 256.0F, 0.6F}, {18.0F, 245.0F, 0.55F}, {17.0F, 238.0F, 0.45F}, {14.8F, 230.0F, 0.35F}},
         {{14.8F, 230.0F, 6.5F, 227.3F, 3.6F}, {15.0F, 230.0F, 21.0F, 227.0F, 2.9F}, {15.2F, 232.0F, 9.0F, 233.8F, 3.4F},
          {17.2F, 238.5F, 21.8F, 234.3F, 3.0F}, {17.2F, 240.0F, 10.0F, 242.5F, 3.4F}, {17.6F, 240.5F, 23.8F, 242.8F, 3.4F}}},
        {{{49.5F, 255.0F, 0.5F}, {49.3F, 243.0F, 0.5F}, {50.2F, 236.0F, 0.45F}, {52.3F, 227.5F, 0.35F}},
         {{52.3F, 228.0F, 47.0F, 220.3F, 3.6F}, {52.4F, 227.8F, 61.5F, 226.0F, 3.4F}, {52.2F, 228.5F, 47.0F, 228.4F, 3.4F},
          {50.2F, 237.0F, 57.0F, 234.6F, 2.8F}, {49.6F, 239.5F, 41.5F, 240.3F, 2.9F}, {49.7F, 239.8F, 55.8F, 244.5F, 3.6F}}},
        {{{78.5F, 256.0F, 0.5F}, {79.0F, 247.0F, 0.5F}, {80.8F, 240.0F, 0.45F}, {83.3F, 231.5F, 0.35F}},
         {{83.2F, 232.0F, 76.3F, 228.4F, 3.2F}, {83.3F, 231.6F, 89.8F, 227.0F, 3.6F}, {83.0F, 233.0F, 88.8F, 236.6F, 3.2F},
          {80.8F, 241.0F, 75.0F, 238.8F, 3.2F}, {80.6F, 241.5F, 87.0F, 242.0F, 2.6F}, {79.8F, 243.8F, 73.0F, 245.2F, 2.9F}}}};
    Standing fern{{{112.5F, 254.0F, 0.75F}, {112.3F, 220.0F, 0.65F}, {111.8F, 190.0F, 0.5F}, {110.5F, 166.0F, 0.25F}}, {}, 2};
    for (int i = 0; i < 42; ++i) {   // leaflets to either side, shorter and steeper towards the tip
        const float up = static_cast<float>(i) / 41.0F, y = 247.0F - 77.0F * up, hand = i % 2 == 0 ? 1.0F : -1.0F;
        const float x = y > 190.0F ? 112.1F : 112.0F - (190.0F - y) * 0.055F, reach = up < 0.12F ? 8.5F + 34.0F * up : up < 0.6F ? 12.6F : 12.6F - 22.0F * (up - 0.6F);
        fern.Leaves.push_back({x, y, x + hand * reach, y - 1.5F - 9.0F * up, 4.3F - 1.3F * up});
    }
    list.push_back(std::move(fern));
    return list;
}

inline const std::vector<Plant> &Plants() {
    static const std::vector<Plant> &plants = *new std::vector<Plant>([] {
        std::vector<Plant> list;
        const auto climbing = [](uint64_t texture, double green) {
            Plant p;
            p.Texture = texture, p.Climbs = true, p.Green = green;
            p.LeafSize = 2.2, p.Extra = 0.45, p.Step = 3.0, p.Shoot = 6.0, p.Apart = 3.6, p.Smallest = 1.35;
            p.Least = 0.32, p.Most = 1.55, p.Sides = 8, p.Sway = 5.0;
            return p;
        };
        const auto roots = [&](uint64_t texture, double most) {
            Plant p = climbing(texture, 99.0);
            p.Stem = 0.95, p.Most = most, p.Least = 0.6, p.Sides = 7, p.Step = 5.0, p.Ease = 8.0;
            return p;
        };
        const auto hanging = [](uint64_t texture, double green) {
            Plant p;
            p.Texture = texture, p.Green = green;
            p.LeafSize = 2.0, p.Extra = 0.15, p.Step = 4.5, p.Shoot = 9.0, p.Apart = 5.5, p.Smallest = 1.5;
            p.Least = 0.32, p.Most = 0.95, p.Sway = 2.0;
            return p;
        };
        const auto ivy = [](uint64_t texture, double green) {
            Plant p;
            p.Texture = texture, p.Green = green, p.Shape = LeafShape::SmallIvy;
            p.LeafSize = 1.75, p.Extra = 0.45, p.Step = 7.0, p.Shoot = 7.0, p.Apart = 3.8, p.Smallest = 1.4;
            p.Least = 0.24, p.Most = 0.6, p.Sway = 3.0, p.Reach = 9.0, p.FreeEnds = true;
            return p;
        };
        {
            Plant p = climbing(0x99E23D44536E1AD6ULL, 1.36);     // the castle grounds
            p.Shoot = 12.0, p.Stem = 0.6, p.Most = 1.05, p.Least = 0.28, p.Sway = 4.0, p.Dark = 0.8, p.Extra = 0.6, p.Shape = LeafShape::Star;
            list.push_back(p);
        }
        for (const uint64_t texture : {0x303244A79E33F6B9ULL, 0xF3D21456042FCC60ULL}) {   // the Forest Temple's walls
            Plant p = climbing(texture, 1.12);
            p.LeafSize = 1.75, p.Extra = 0.5, p.Apart = 5.5, p.Smallest = 2.2, p.Step = 8.0, p.Shoot = 16.0, p.Sides = 4, p.Light = 1.15;
            p.Stem = 0.6, p.Most = 0.7, p.Shape = LeafShape::Heart;
            list.push_back(p);
        }
        // (The Deku Tree's climbing roots, 0xD790C793809FF997 and two more, stay flat: painted so close together, they are
        // a relief of thick roots there, which the net traced from them is not.)
        {
            Plant p = roots(0xAC586B554EE521E1ULL, 3.2);         // Dodongo's Cavern: a net of them hung free
            p.Climbs = false, p.Sway = 1.5;
            list.push_back(p);
        }
        // (Nor do those inside Jabu-Jabu, 0x494191592F0066F6, for the same reason.)
        for (const uint64_t texture : {0x9220C6D95EF97C90ULL, 0x32F0A46EF0D9386CULL}) {   // the courtyard
            list.push_back(ivy(texture, 1.3));
            if (texture == 0x32F0A46EF0D9386CULL) list.back().Fills = 3.0;
        }
        {
            Plant p = climbing(0x748E472BA9E091F7ULL, 1.08);     // painted on a wall in Kokiri Forest
            p.Where = {{0.0F, 0.5F, 0.0F, 0.5F}};
            p.Extra = 0.9, p.Step = 4.0, p.Shoot = 0.0, p.Stem = 0.8, p.Least = 0.42, p.Most = 1.35, p.Light = 0.9, p.Sides = 7, p.Sway = 4.5, p.Reach = 12.0;
            p.Shape = LeafShape::Star;
            p.Painted = {
                {11.0F, 7.3F, 6.5F, 12.5F, 6.0F}, {17.0F, 5.5F, 18.3F, 9.4F, 4.5F}, {21.8F, 8.2F, 24.6F, 12.8F, 5.5F},
                {20.8F, 13.3F, 21.3F, 18.5F, 6.0F}, {57.5F, 5.0F, 55.7F, 12.0F, 7.0F}, {68.7F, 7.9F, 63.3F, 14.0F, 7.0F},
                {74.6F, 3.7F, 73.7F, 9.2F, 9.0F}, {81.2F, 8.3F, 84.2F, 17.0F, 7.0F}, {88.7F, 5.0F, 85.0F, 10.0F, 6.0F},
                {87.5F, 12.0F, 90.5F, 16.5F, 4.5F}, {93.5F, 10.0F, 91.5F, 16.0F, 5.0F}, {121.5F, 5.0F, 124.7F, 11.5F, 8.0F},
                {74.0F, 9.2F, 77.3F, 16.0F, 4.5F}, {53.2F, 11.5F, 52.2F, 19.0F, 4.7F}, {62.5F, 14.0F, 58.0F, 20.8F, 6.0F},
                {6.5F, 17.5F, 3.0F, 25.2F, 7.5F}, {14.5F, 17.0F, 11.7F, 21.7F, 4.0F}, {28.0F, 16.5F, 32.0F, 22.0F, 6.5F},
                {38.0F, 15.2F, 37.2F, 23.4F, 6.0F}, {45.5F, 16.5F, 43.0F, 22.5F, 5.5F}, {18.5F, 22.2F, 17.2F, 31.3F, 9.0F},
                {46.5F, 21.5F, 44.5F, 29.2F, 6.5F}, {63.5F, 21.0F, 59.5F, 26.5F, 5.5F}, {51.0F, 25.0F, 56.0F, 31.0F, 5.5F},
                {71.0F, 18.2F, 75.5F, 27.0F, 6.5F}, {70.0F, 25.0F, 69.5F, 31.5F, 6.5F}, {99.5F, 14.8F, 101.5F, 22.8F, 8.0F},
                {94.0F, 23.0F, 92.5F, 31.6F, 8.0F}, {97.0F, 25.5F, 99.0F, 30.0F, 4.0F}, {112.5F, 22.2F, 109.3F, 28.0F, 6.0F},
                {120.5F, 14.5F, 124.7F, 23.0F, 9.5F}, {79.5F, 26.0F, 80.7F, 34.8F, 7.0F}, {27.0F, 28.0F, 31.8F, 35.2F, 6.5F},
                {49.5F, 31.0F, 45.3F, 37.3F, 7.0F}, {53.0F, 31.2F, 55.0F, 36.7F, 5.5F}, {64.5F, 28.5F, 60.5F, 36.0F, 7.5F},
                {20.5F, 34.8F, 17.5F, 41.5F, 6.0F}, {40.0F, 35.0F, 41.5F, 39.0F, 5.0F}, {28.5F, 36.8F, 33.0F, 42.5F, 6.5F},
                {74.0F, 34.0F, 73.0F, 40.0F, 6.0F}, {68.0F, 36.5F, 67.0F, 42.7F, 5.5F}, {61.5F, 40.0F, 60.0F, 45.5F, 5.5F},
                {101.5F, 32.0F, 104.8F, 42.5F, 6.5F}, {110.7F, 34.8F, 111.0F, 41.3F, 6.5F}, {109.5F, 28.5F, 112.0F, 33.0F, 6.0F},
                {118.0F, 30.0F, 119.0F, 36.6F, 6.5F}, {94.0F, 37.8F, 93.0F, 46.3F, 8.0F}, {71.5F, 41.0F, 75.7F, 46.8F, 6.0F},
                {19.5F, 41.0F, 15.2F, 50.2F, 7.0F}, {14.5F, 41.0F, 11.5F, 44.5F, 3.5F}, {27.0F, 43.5F, 31.2F, 51.0F, 7.0F},
                {44.5F, 44.0F, 47.3F, 50.7F, 6.5F}, {38.5F, 45.5F, 35.2F, 51.0F, 6.0F}, {66.5F, 45.5F, 61.3F, 50.7F, 6.5F},
                {78.5F, 46.0F, 80.8F, 52.2F, 6.0F}, {97.0F, 43.5F, 98.5F, 50.5F, 4.7F}, {40.5F, 51.5F, 38.7F, 59.0F, 7.5F},
                {52.0F, 53.0F, 47.0F, 61.5F, 7.0F}, {64.0F, 51.5F, 64.3F, 57.4F, 6.0F}, {76.0F, 52.5F, 77.8F, 59.5F, 6.0F},
                {9.0F, 54.0F, 6.3F, 60.3F, 6.0F}, {13.7F, 58.0F, 15.0F, 65.5F, 7.0F}, {35.2F, 60.5F, 31.2F, 68.4F, 7.5F},
                {45.5F, 61.0F, 42.2F, 66.7F, 6.0F}, {59.5F, 60.0F, 56.5F, 66.5F, 6.5F}, {53.0F, 58.5F, 55.0F, 62.0F, 4.0F},
                {69.8F, 57.5F, 68.8F, 64.4F, 8.0F}, {120.5F, 51.5F, 117.3F, 59.0F, 7.0F}, {98.5F, 57.0F, 94.5F, 63.5F, 5.5F},
                {102.0F, 63.5F, 100.0F, 67.5F, 4.5F}, {107.0F, 64.5F, 109.3F, 72.0F, 7.5F}, {101.5F, 68.2F, 97.5F, 74.3F, 6.0F},
                {8.0F, 64.5F, 6.2F, 72.0F, 7.0F}, {51.5F, 65.0F, 49.5F, 69.3F, 4.5F}, {55.5F, 68.0F, 54.8F, 73.6F, 6.0F},
                {61.0F, 66.5F, 66.5F, 71.0F, 5.0F}, {42.0F, 67.0F, 40.0F, 72.0F, 4.5F}, {85.0F, 64.5F, 85.5F, 70.0F, 5.5F},
                {83.5F, 69.5F, 81.0F, 77.0F, 7.0F}, {48.5F, 71.0F, 47.7F, 77.5F, 6.0F}, {55.0F, 74.5F, 57.3F, 81.5F, 6.5F},
                {46.5F, 77.5F, 43.2F, 83.5F, 6.0F}, {27.0F, 75.0F, 30.5F, 82.7F, 7.5F}, {122.5F, 68.3F, 126.0F, 74.2F, 7.0F},
                {118.5F, 75.0F, 117.6F, 82.3F, 7.0F}, {90.0F, 75.0F, 89.0F, 82.0F, 8.0F}, {95.5F, 80.2F, 98.7F, 84.8F, 4.7F},
                {20.0F, 81.5F, 17.7F, 88.7F, 8.0F}, {50.5F, 82.2F, 50.0F, 89.8F, 6.0F}, {85.0F, 82.0F, 82.7F, 90.6F, 8.0F},
                {28.2F, 85.7F, 31.2F, 91.4F, 5.0F}, {21.0F, 90.0F, 17.0F, 95.0F, 5.5F}, {15.0F, 87.5F, 11.3F, 92.3F, 4.0F},
                {24.0F, 94.5F, 23.2F, 102.0F, 7.0F}, {42.3F, 90.0F, 44.5F, 97.6F, 7.0F}, {50.5F, 94.7F, 52.0F, 103.5F, 9.0F},
                {37.5F, 101.0F, 34.5F, 108.2F, 7.0F}, {34.5F, 108.0F, 29.5F, 112.0F, 5.5F}, {37.2F, 110.5F, 38.2F, 116.4F, 6.0F},
                {41.5F, 105.0F, 42.5F, 110.5F, 5.0F}, {47.0F, 104.0F, 50.0F, 109.0F, 5.0F}, {94.0F, 89.5F, 97.0F, 97.0F, 8.0F},
                {86.0F, 95.3F, 83.0F, 103.0F, 7.0F}, {87.0F, 101.5F, 89.5F, 107.0F, 5.5F}, {100.5F, 100.0F, 97.5F, 105.5F, 7.0F},
                {98.5F, 105.5F, 94.7F, 111.0F, 5.5F}, {102.0F, 107.0F, 104.5F, 112.5F, 6.0F}, {113.5F, 95.0F, 109.8F, 101.3F, 6.5F},
                {114.7F, 101.5F, 114.2F, 108.3F, 7.0F}, {116.0F, 88.5F, 114.0F, 95.0F, 5.5F}, {121.5F, 83.0F, 124.5F, 89.7F, 7.0F},
                {120.0F, 93.0F, 121.5F, 98.5F, 5.0F}, {9.0F, 103.0F, 4.5F, 109.0F, 6.5F}, {11.0F, 104.5F, 13.3F, 110.5F, 5.0F}};
            p.Strands = {
                {0.8F, {{23.5F, 5.0F}, {28.0F, 8.5F}, {33.0F, 11.5F}, {39.0F, 13.0F}, {45.0F, 12.3F}, {51.0F, 10.0F}, {56.0F, 7.5F}, {62.0F, 7.5F},
                    {65.0F, 3.5F}}},
                {0.8F, {{94.0F, 7.5F}, {98.0F, 12.0F}, {102.0F, 14.7F}, {107.0F, 15.2F}, {111.0F, 13.0F}, {114.0F, 8.0F}, {118.0F, 4.0F}}},
                {0.95F, {{8.0F, 13.0F}, {7.0F, 20.0F}, {7.5F, 27.0F}, {9.5F, 33.0F}, {10.2F, 40.0F}, {10.0F, 46.0F}, {13.0F, 51.0F}, {18.0F, 53.7F},
                    {24.0F, 53.5F}, {29.0F, 50.5F}, {33.0F, 45.0F}, {34.3F, 38.0F}, {33.0F, 31.0F}, {30.0F, 24.0F}, {27.0F, 17.0F}, {24.0F, 12.0F}}},
                {0.6F, {{7.0F, 29.0F}, {6.0F, 37.0F}, {4.0F, 44.0F}, {3.7F, 50.0F}, {5.5F, 57.0F}, {7.0F, 63.0F}, {7.5F, 68.0F}}},
                {0.6F, {{30.0F, 23.0F}, {35.0F, 27.0F}, {40.0F, 30.5F}, {46.0F, 32.5F}, {52.0F, 32.0F}, {57.0F, 29.0F}, {60.5F, 25.0F},
                    {62.0F, 20.0F}}},
                {0.8F, {{58.5F, 29.0F}, {58.0F, 36.0F}, {56.0F, 43.0F}, {52.5F, 49.0F}, {48.0F, 53.5F}}},
                {0.7F, {{47.0F, 48.5F}, {52.0F, 51.5F}, {58.0F, 53.0F}, {63.0F, 52.3F}, {68.0F, 51.0F}}},
                {0.5F, {{56.5F, 43.0F}, {58.5F, 48.0F}, {60.5F, 52.5F}}},
                {0.95F, {{99.0F, 22.0F}, {97.0F, 27.0F}, {91.0F, 32.0F}, {85.0F, 38.0F}, {80.0F, 44.0F}, {76.0F, 48.0F}}},
                {0.7F, {{75.0F, 9.0F}, {77.0F, 14.0F}, {79.5F, 19.0F}, {83.0F, 25.0F}, {86.0F, 30.5F}, {88.0F, 34.5F}}},
                {0.95F, {{121.0F, 22.0F}, {121.0F, 30.0F}, {120.0F, 38.0F}, {116.7F, 44.0F}, {112.0F, 52.0F}, {111.3F, 57.5F}, {113.3F, 62.0F},
                    {115.5F, 66.0F}}},
                {0.95F, {{125.0F, 48.0F}, {121.0F, 56.0F}, {118.7F, 60.7F}, {115.3F, 67.0F}, {111.5F, 75.5F}, {110.3F, 82.0F}, {111.0F, 88.0F},
                    {110.5F, 94.0F}, {110.3F, 102.0F}, {109.0F, 109.0F}, {105.0F, 114.0F}, {100.5F, 116.0F}, {96.0F, 115.0F}, {92.5F, 111.5F},
                    {91.3F, 106.0F}, {91.0F, 100.0F}, {89.0F, 92.0F}}},
                {0.7F, {{115.5F, 44.6F}, {111.5F, 46.0F}, {107.5F, 48.5F}, {103.0F, 50.4F}, {98.7F, 50.0F}}},
                {0.8F, {{98.0F, 44.0F}, {100.5F, 50.5F}, {103.0F, 55.0F}, {107.5F, 58.5F}, {112.5F, 59.4F}, {117.0F, 57.0F}}},
                {0.95F, {{94.0F, 38.0F}, {91.0F, 43.5F}, {88.0F, 48.0F}, {85.0F, 53.3F}, {83.3F, 58.3F}, {83.2F, 62.0F}, {81.3F, 67.3F},
                    {78.8F, 74.8F}, {75.5F, 81.5F}, {74.2F, 87.3F}, {74.2F, 92.3F}, {75.4F, 98.0F}}},
                {0.9F, {{93.7F, 45.0F}, {91.7F, 53.3F}, {90.8F, 61.0F}, {90.0F, 65.0F}, {91.3F, 68.6F}, {95.0F, 71.5F}, {99.2F, 74.4F},
                    {101.3F, 78.6F}, {102.0F, 83.2F}, {102.0F, 87.0F}, {102.8F, 94.0F}, {104.5F, 101.5F}, {110.5F, 104.0F}}},
                {0.75F, {{97.0F, 81.0F}, {98.0F, 85.0F}, {101.0F, 86.5F}, {105.0F, 86.7F}, {108.5F, 84.5F}, {110.5F, 81.0F}}},
                {1.0F, {{15.5F, 61.5F}, {17.0F, 65.7F}, {16.3F, 73.0F}, {12.5F, 79.0F}, {8.0F, 85.0F}, {6.0F, 90.7F}, {6.2F, 97.3F}, {7.5F, 103.0F},
                    {11.0F, 110.0F}, {14.5F, 117.3F}}},
                {0.9F, {{12.5F, 70.0F}, {13.7F, 80.0F}, {13.8F, 88.0F}, {14.3F, 98.0F}, {15.0F, 106.0F}, {17.0F, 111.0F}, {20.0F, 113.0F},
                    {25.0F, 111.5F}, {28.8F, 106.5F}, {29.2F, 98.0F}, {30.8F, 91.5F}, {36.0F, 86.5F}, {42.5F, 82.7F}, {46.0F, 79.0F}}},
                {0.95F, {{14.3F, 95.0F}, {17.5F, 103.0F}, {21.7F, 110.0F}, {25.7F, 115.0F}, {27.5F, 119.5F}}},
                {0.8F, {{21.5F, 53.5F}, {22.3F, 60.0F}, {24.2F, 66.0F}, {26.8F, 68.5F}, {29.6F, 67.0F}, {30.6F, 62.5F}, {27.5F, 60.0F},
                    {25.0F, 63.0F}, {23.3F, 70.0F}, {22.2F, 77.0F}, {24.0F, 83.0F}, {29.0F, 85.3F}, {35.0F, 86.5F}}},
                {0.65F, {{33.0F, 61.0F}, {35.0F, 67.0F}, {37.5F, 73.0F}, {39.0F, 79.0F}, {40.0F, 84.0F}}},
                {0.9F, {{54.0F, 75.0F}, {56.0F, 79.0F}, {60.0F, 82.5F}, {65.0F, 84.8F}, {70.0F, 84.0F}, {75.0F, 81.0F}}},
                {0.9F, {{55.5F, 78.5F}, {54.2F, 83.2F}, {58.3F, 88.2F}, {61.2F, 94.8F}, {63.0F, 101.5F}, {63.7F, 110.5F}}},
                {0.9F, {{52.0F, 95.0F}, {54.0F, 99.0F}, {56.0F, 104.0F}, {59.5F, 108.5F}, {65.0F, 111.0F}, {71.0F, 110.0F}, {76.5F, 106.5F},
                    {81.0F, 102.0F}, {84.0F, 97.0F}}},
                {0.85F, {{64.0F, 110.7F}, {68.0F, 110.3F}, {72.0F, 113.5F}, {76.0F, 118.0F}, {74.5F, 122.0F}}},
                {0.6F, {{76.0F, 118.0F}, {83.0F, 119.5F}, {88.0F, 117.5F}, {90.0F, 112.0F}}},
                {0.6F, {{64.5F, 84.8F}, {67.5F, 91.0F}, {69.0F, 94.5F}}},
                {0.7F, {{69.0F, 58.0F}, {67.5F, 64.0F}, {68.0F, 71.0F}, {67.5F, 78.0F}, {67.3F, 84.5F}}},
                {0.55F, {{71.0F, 60.0F}, {72.5F, 65.0F}, {72.5F, 73.0F}, {71.0F, 80.0F}, {70.3F, 84.0F}}},
                {0.7F, {{114.5F, 102.0F}, {115.5F, 112.0F}, {112.5F, 121.0F}}},
                {0.7F, {{100.5F, 116.0F}, {103.0F, 119.5F}, {104.5F, 121.8F}}},
                {0.75F, {{28.5F, 106.0F}, {34.0F, 114.0F}, {38.0F, 118.0F}, {41.0F, 120.5F}}},
                {0.6F, {{41.0F, 106.0F}, {43.0F, 114.0F}, {43.3F, 120.5F}}},
                {0.6F, {{57.5F, 106.0F}, {55.0F, 114.0F}, {53.0F, 120.0F}}},
                {0.7F, {{64.0F, 111.0F}, {61.0F, 114.5F}, {58.8F, 119.0F}}},
                {0.6F, {{7.0F, 102.0F}, {5.8F, 110.0F}, {5.3F, 118.0F}}},
                {0.5F, {{121.0F, 28.0F}, {123.0F, 33.0F}, {125.0F, 40.0F}, {125.3F, 46.0F}, {124.0F, 51.0F}}},
                {0.5F, {{115.5F, 66.0F}, {118.0F, 71.0F}, {118.5F, 78.0F}, {116.5F, 88.0F}, {115.0F, 95.0F}, {114.7F, 102.0F}}},
                {0.5F, {{15.0F, 8.0F}, {14.0F, 16.0F}, {16.5F, 23.0F}, {19.0F, 30.0F}, {19.5F, 38.0F}, {17.0F, 46.0F}, {15.0F, 52.0F}}},
                {0.5F, {{46.0F, 32.5F}, {43.0F, 29.0F}, {45.0F, 22.0F}, {46.0F, 15.0F}, {46.0F, 12.0F}}},
                {0.5F, {{53.0F, 9.5F}, {51.5F, 19.0F}, {52.0F, 26.0F}, {55.0F, 31.0F}}},
                {0.55F, {{70.0F, 7.0F}, {70.5F, 16.0F}, {71.5F, 24.0F}, {74.0F, 32.0F}, {74.0F, 40.0F}, {76.0F, 47.0F}, {79.0F, 52.0F},
                    {82.5F, 60.0F}}},
                {0.5F, {{64.0F, 22.0F}, {64.5F, 30.0F}, {66.0F, 37.0F}, {66.5F, 45.0F}, {64.5F, 52.0F}, {68.0F, 58.0F}}},
                {0.5F, {{38.0F, 13.0F}, {38.0F, 24.0F}, {38.0F, 34.0F}, {40.0F, 42.0F}, {42.5F, 48.0F}, {41.0F, 54.0F}, {43.0F, 61.0F},
                    {47.5F, 67.0F}, {48.5F, 72.0F}, {49.5F, 79.0F}, {50.0F, 86.0F}}},
                {0.5F, {{40.0F, 84.0F}, {42.0F, 90.0F}}},
                {0.5F, {{100.0F, 13.5F}, {101.5F, 22.0F}, {101.5F, 30.0F}, {103.0F, 37.0F}, {103.5F, 44.0F}, {103.0F, 50.0F}}},
                {0.5F, {{108.0F, 15.0F}, {110.0F, 23.0F}, {111.5F, 31.0F}, {111.5F, 38.0F}, {111.5F, 46.0F}}},
                {0.45F, {{100.0F, 50.3F}, {98.2F, 57.0F}, {101.0F, 64.0F}, {99.5F, 74.0F}}},
                {0.55F, {{83.2F, 62.0F}, {85.0F, 68.0F}, {83.5F, 75.0F}, {84.5F, 83.0F}, {84.0F, 91.0F}, {85.5F, 97.0F}, {87.5F, 103.0F},
                    {88.0F, 110.0F}}}};
            list.push_back(p);
        }
        {
            Plant p = climbing(0xD801A3C199EB6D27ULL, 1.25);     // and on one of the castle grounds'
            p.Where = {{0.5F, 0.75F, 0.0F, 0.5F}};
            p.Extra = 0.3, p.Step = 4.0, p.Shoot = 0.0, p.Stem = 0.78, p.Least = 0.4, p.Most = 1.5, p.Sides = 7, p.Sway = 4.0, p.Reach = 12.0;
            p.Shape = LeafShape::Heart;
            Plant other = p;
            other.Green = other.Bark = 1.35, other.Dark = 0.78, other.Most = 4.0, other.Sides = 9, other.Shape = LeafShape::Star;
            p.Painted = {
                {159.5F, 15.5F, 163.0F, 18.0F, 4.0F}, {184.0F, 15.5F, 188.0F, 19.0F, 4.5F}, {180.0F, 17.5F, 176.0F, 20.5F, 4.0F},
                {159.5F, 20.0F, 163.0F, 23.5F, 4.0F}, {151.0F, 20.0F, 147.5F, 22.5F, 3.5F}, {141.5F, 24.0F, 139.0F, 28.5F, 4.5F},
                {179.5F, 24.0F, 184.0F, 27.0F, 4.5F}, {167.0F, 24.5F, 163.0F, 27.5F, 4.0F}, {136.0F, 29.5F, 140.0F, 32.5F, 4.5F},
                {168.0F, 28.0F, 171.0F, 32.5F, 5.0F}, {178.5F, 28.0F, 174.5F, 31.0F, 4.0F}, {135.5F, 32.5F, 131.5F, 37.0F, 4.5F},
                {151.0F, 31.5F, 155.5F, 35.5F, 4.5F}, {178.0F, 30.0F, 181.5F, 34.0F, 4.0F}, {145.0F, 32.0F, 148.5F, 36.0F, 4.0F},
                {136.5F, 38.0F, 140.5F, 42.5F, 5.0F}, {144.5F, 40.0F, 147.5F, 44.5F, 4.5F}, {157.0F, 40.0F, 161.0F, 44.0F, 5.0F},
                {168.0F, 37.5F, 173.0F, 40.5F, 4.5F}, {180.0F, 37.0F, 175.5F, 41.0F, 5.0F}, {184.0F, 40.0F, 188.5F, 44.5F, 4.5F},
                {134.5F, 43.0F, 130.5F, 47.0F, 4.5F}, {137.0F, 45.5F, 141.5F, 50.0F, 5.0F}, {159.5F, 47.0F, 163.0F, 52.0F, 4.5F},
                {183.0F, 47.0F, 178.0F, 51.5F, 4.5F}, {149.5F, 48.0F, 152.0F, 53.0F, 4.5F}, {170.5F, 52.0F, 166.0F, 55.5F, 4.0F},
                {183.5F, 51.5F, 189.0F, 55.5F, 5.0F}, {136.0F, 54.0F, 132.0F, 59.5F, 4.5F}, {183.0F, 55.5F, 179.5F, 60.0F, 4.5F},
                {156.0F, 62.0F, 150.0F, 65.0F, 4.5F}, {138.0F, 62.5F, 131.5F, 65.0F, 4.5F}, {139.5F, 64.0F, 143.5F, 68.0F, 4.0F},
                {183.5F, 65.0F, 188.0F, 68.0F, 4.0F}, {137.0F, 67.5F, 131.5F, 70.5F, 4.5F}, {159.5F, 69.5F, 157.0F, 75.0F, 5.0F},
                {156.0F, 67.5F, 151.0F, 69.5F, 4.0F}, {170.0F, 73.0F, 166.5F, 77.0F, 4.5F}, {179.0F, 74.5F, 184.0F, 78.5F, 5.0F},
                {176.0F, 77.5F, 171.5F, 80.0F, 4.0F}, {135.5F, 80.5F, 140.5F, 84.5F, 4.5F}, {153.0F, 81.5F, 159.5F, 84.5F, 4.0F},
                {134.0F, 85.5F, 128.8F, 89.5F, 4.5F}, {176.0F, 85.5F, 172.0F, 88.5F, 4.0F}, {184.0F, 84.0F, 189.5F, 88.5F, 5.0F},
                {152.0F, 87.5F, 147.5F, 89.5F, 4.0F}, {168.0F, 89.5F, 163.5F, 93.0F, 4.5F}, {152.5F, 91.8F, 158.5F, 94.0F, 4.0F},
                {183.0F, 92.0F, 178.5F, 96.5F, 5.0F}, {159.5F, 98.5F, 163.5F, 104.0F, 5.5F}, {183.5F, 97.5F, 188.5F, 100.5F, 4.0F},
                {137.0F, 100.0F, 132.0F, 104.0F, 4.5F}, {151.0F, 101.0F, 146.5F, 104.5F, 4.5F}, {179.5F, 104.0F, 184.5F, 107.5F, 4.5F},
                {136.0F, 107.5F, 140.0F, 111.5F, 5.0F}, {178.0F, 108.0F, 173.5F, 111.5F, 4.5F}, {146.5F, 112.0F, 141.5F, 115.5F, 4.5F},
                {160.0F, 116.0F, 157.0F, 119.5F, 4.5F}, {165.0F, 117.0F, 168.0F, 121.5F, 5.5F}, {159.5F, 110.5F, 164.0F, 113.0F, 4.0F},
                {178.5F, 114.0F, 179.0F, 120.0F, 4.0F}};
            p.Strands = {
                {0.7F, {{153.0F, 24.0F}, {157.0F, 26.5F}, {160.5F, 28.5F}, {165.5F, 30.5F}, {171.0F, 30.8F}, {177.0F, 29.5F}, {181.0F, 26.0F}}},
                {0.8F, {{144.5F, 36.5F}, {143.8F, 45.0F}, {143.8F, 55.7F}, {145.3F, 61.8F}, {148.0F, 69.5F}, {151.8F, 75.7F}, {158.0F, 77.2F},
                    {161.0F, 81.0F}, {163.0F, 88.0F}, {165.0F, 93.4F}, {168.0F, 97.6F}, {171.8F, 98.0F}, {175.7F, 95.0F}, {178.0F, 89.5F},
                    {179.0F, 83.4F}}},
                {0.65F, {{146.0F, 47.0F}, {148.4F, 55.7F}, {151.0F, 59.5F}, {153.0F, 62.0F}}},
                {0.7F, {{163.4F, 33.0F}, {166.5F, 38.8F}, {170.0F, 42.6F}, {172.6F, 46.5F}, {173.5F, 52.0F}}},
                {0.75F, {{157.0F, 63.8F}, {164.0F, 63.0F}, {168.8F, 59.5F}, {171.8F, 55.7F}, {176.5F, 51.8F}, {182.0F, 47.5F}}},
                {0.65F, {{176.0F, 38.0F}, {175.0F, 45.0F}, {173.8F, 51.0F}, {172.0F, 55.5F}}},
                {0.65F, {{164.5F, 62.0F}, {169.0F, 67.2F}, {175.0F, 68.0F}, {179.5F, 66.8F}, {182.0F, 62.0F}, {182.0F, 57.0F}}},
                {0.7F, {{138.0F, 66.0F}, {136.5F, 75.0F}, {138.8F, 78.0F}, {142.6F, 78.4F}, {145.7F, 75.7F}, {147.5F, 69.0F}}},
                {0.7F, {{136.5F, 76.0F}, {136.0F, 85.0F}, {137.2F, 91.0F}, {140.3F, 95.7F}, {142.2F, 102.0F}, {143.0F, 106.0F}, {147.0F, 110.5F},
                    {152.0F, 112.5F}, {157.0F, 112.5F}, {160.5F, 111.0F}}},
                {0.7F, {{147.0F, 74.0F}, {146.8F, 82.0F}, {146.0F, 89.5F}, {146.8F, 95.0F}, {150.0F, 100.3F}, {152.6F, 103.0F}, {155.7F, 107.2F},
                    {157.6F, 112.5F}}},
                {0.55F, {{168.8F, 67.0F}, {167.2F, 73.0F}, {163.0F, 77.0F}, {160.0F, 80.0F}}},
                {0.55F, {{160.5F, 28.5F}, {160.3F, 34.0F}, {159.5F, 41.0F}, {160.0F, 48.0F}, {162.0F, 53.0F}, {162.5F, 58.0F}, {164.5F, 62.5F}}},
                {0.55F, {{169.0F, 67.0F}, {174.0F, 71.5F}, {179.5F, 76.0F}, {179.5F, 84.0F}}},
                {0.55F, {{177.5F, 91.0F}, {179.5F, 98.0F}, {178.8F, 103.0F}, {177.5F, 107.0F}, {174.5F, 111.5F}}},
                {0.55F, {{168.0F, 97.5F}, {169.0F, 105.0F}, {169.3F, 111.0F}, {167.0F, 117.5F}}},
                {0.55F, {{142.0F, 25.0F}, {144.0F, 31.0F}, {144.5F, 37.0F}}},
                {0.5F, {{181.0F, 26.0F}, {181.5F, 34.0F}, {184.0F, 40.0F}, {185.0F, 48.0F}, {185.5F, 54.0F}, {183.0F, 59.0F}, {184.0F, 66.0F}}},
                {0.5F, {{137.5F, 30.0F}, {136.5F, 40.0F}, {138.0F, 47.0F}, {136.5F, 55.0F}, {138.5F, 62.0F}, {138.0F, 67.0F}}},
                {0.5F, {{179.0F, 83.4F}, {184.0F, 87.0F}, {185.0F, 94.0F}, {184.0F, 98.5F}, {181.0F, 104.0F}}},
                {0.5F, {{160.5F, 28.5F}, {161.0F, 22.0F}, {160.5F, 16.0F}}},
                {0.5F, {{153.0F, 24.0F}, {149.0F, 21.0F}}},
                {0.5F, {{160.5F, 111.0F}, {160.0F, 117.0F}}},
                {0.5F, {{175.5F, 111.0F}, {178.5F, 115.0F}}},
                {0.5F, {{142.5F, 104.0F}, {137.0F, 107.5F}}},
                {0.5F, {{142.0F, 100.0F}, {136.5F, 101.0F}}},
                {0.5F, {{144.0F, 110.0F}, {143.0F, 114.0F}}},
                {0.5F, {{181.0F, 26.0F}, {180.5F, 19.0F}, {185.0F, 16.5F}}}};
            other.Painted = {
                {139.5F, 9.5F, 138.0F, 15.5F, 6.0F}, {145.0F, 10.0F, 143.0F, 17.0F, 7.0F}, {141.0F, 14.0F, 137.0F, 18.5F, 5.0F},
                {157.0F, 8.5F, 153.0F, 14.5F, 7.0F}, {161.5F, 8.0F, 160.5F, 16.0F, 9.0F}, {166.0F, 9.0F, 165.0F, 16.0F, 7.0F},
                {180.0F, 6.5F, 180.5F, 16.0F, 9.0F}, {177.0F, 15.0F, 177.3F, 25.0F, 7.5F}, {184.0F, 11.0F, 188.0F, 17.0F, 6.0F},
                {173.0F, 9.0F, 174.5F, 16.5F, 6.0F}, {157.0F, 14.5F, 154.5F, 20.0F, 5.0F}, {136.5F, 11.0F, 132.5F, 15.5F, 5.0F},
                {156.5F, 27.0F, 153.0F, 33.0F, 6.5F}, {144.0F, 33.5F, 142.5F, 41.5F, 6.0F}, {148.3F, 32.0F, 145.5F, 38.5F, 4.5F},
                {154.0F, 36.0F, 154.0F, 43.5F, 7.0F}, {152.5F, 34.5F, 149.0F, 40.0F, 5.0F}, {159.5F, 41.0F, 160.5F, 51.0F, 8.0F},
                {153.5F, 45.5F, 151.5F, 57.0F, 9.0F}, {158.0F, 50.5F, 161.5F, 59.5F, 8.0F}, {141.5F, 49.0F, 135.5F, 53.5F, 6.0F},
                {146.0F, 45.5F, 147.3F, 52.5F, 6.0F}, {171.5F, 32.0F, 171.0F, 38.0F, 5.0F}, {178.0F, 31.0F, 178.5F, 38.5F, 7.5F},
                {171.5F, 37.5F, 175.3F, 45.0F, 5.5F}, {168.0F, 55.5F, 167.5F, 63.0F, 8.0F}, {160.0F, 60.0F, 162.0F, 69.5F, 4.5F},
                {168.0F, 64.0F, 171.5F, 69.5F, 5.0F}, {167.0F, 63.5F, 165.3F, 69.0F, 4.5F}, {167.0F, 68.5F, 165.5F, 73.5F, 4.0F},
                {170.0F, 72.5F, 172.5F, 77.5F, 4.0F}, {160.0F, 73.0F, 158.5F, 86.0F, 6.5F}, {140.5F, 79.0F, 135.3F, 87.5F, 7.0F},
                {152.0F, 79.0F, 153.5F, 87.5F, 5.0F}, {141.5F, 75.5F, 142.0F, 79.5F, 5.0F}, {141.5F, 102.0F, 146.5F, 107.5F, 6.5F},
                {169.0F, 103.0F, 166.5F, 110.5F, 7.0F}, {170.5F, 97.0F, 171.0F, 103.5F, 6.0F}, {139.5F, 96.5F, 135.5F, 100.0F, 4.0F},
                {177.0F, 64.5F, 180.3F, 66.0F, 3.0F}, {179.5F, 51.5F, 177.5F, 56.5F, 3.5F}, {172.5F, 84.5F, 168.8F, 85.5F, 3.0F},
                {172.0F, 85.0F, 170.5F, 90.0F, 3.0F}, {138.0F, 71.0F, 135.5F, 73.5F, 3.5F}};
            other.Strands = {
                {2.2F, {{162.8F, 16.3F}, {159.7F, 24.0F}, {156.6F, 31.7F}, {155.5F, 36.3F}, {157.8F, 42.5F}, {159.3F, 48.6F}, {158.2F, 56.3F},
                    {155.5F, 62.5F}, {154.3F, 69.4F}, {156.6F, 77.0F}, {159.7F, 84.0F}, {164.3F, 90.0F}, {169.0F, 97.0F}, {172.0F, 104.8F},
                    {174.0F, 111.7F}, {174.7F, 121.7F}}},
                {1.8F, {{159.7F, 11.7F}, {161.2F, 19.4F}, {162.8F, 26.3F}, {167.4F, 31.0F}, {169.3F, 35.5F}, {165.8F, 40.0F}, {161.2F, 42.5F},
                    {159.3F, 48.0F}}},
                {2.0F, {{147.4F, 41.0F}, {142.8F, 47.0F}, {139.0F, 54.8F}, {136.2F, 62.5F}, {137.0F, 68.6F}, {140.5F, 74.8F}, {143.5F, 81.7F},
                    {148.0F, 87.0F}, {154.3F, 91.0F}, {159.0F, 94.8F}, {160.8F, 102.5F}, {161.2F, 111.7F}, {162.8F, 121.7F}}},
                {0.9F, {{149.3F, 14.0F}, {149.3F, 17.0F}, {146.0F, 26.0F}, {147.0F, 33.0F}, {147.4F, 41.0F}}},
                {1.6F, {{154.3F, 63.2F}, {148.2F, 66.3F}, {145.8F, 71.0F}, {146.2F, 78.0F}, {148.5F, 84.0F}, {152.0F, 90.0F}}},
                {1.2F, {{161.5F, 42.5F}, {164.0F, 50.0F}, {163.5F, 58.0F}, {161.5F, 66.0F}, {159.8F, 74.0F}, {159.0F, 82.0F}}},
                {0.8F, {{141.6F, 14.0F}, {141.6F, 17.0F}, {139.7F, 25.5F}, {139.0F, 32.5F}, {142.0F, 40.0F}, {143.5F, 46.0F}}},
                {1.0F, {{143.0F, 81.0F}, {141.2F, 91.7F}, {139.0F, 99.4F}, {137.8F, 106.3F}, {139.0F, 113.0F}, {142.8F, 121.7F}}},
                {0.6F, {{144.7F, 83.0F}, {144.7F, 88.6F}, {147.4F, 97.0F}, {154.3F, 102.5F}, {154.7F, 113.0F}, {155.5F, 121.7F}}},
                {0.55F, {{138.7F, 101.0F}, {141.2F, 110.0F}, {144.7F, 115.5F}}},
                {0.9F, {{176.0F, 11.0F}, {176.0F, 20.0F}, {174.5F, 28.0F}, {172.5F, 33.0F}, {172.0F, 39.0F}}},
                {0.6F, {{174.5F, 28.0F}, {177.0F, 36.0F}, {180.0F, 44.0F}, {179.5F, 51.0F}, {178.0F, 56.0F}}},
                {0.6F, {{165.8F, 40.0F}, {167.4F, 42.5F}, {171.0F, 51.7F}, {176.6F, 64.0F}, {178.2F, 71.7F}, {175.8F, 81.0F}, {172.8F, 84.8F},
                    {176.6F, 89.4F}, {177.4F, 98.6F}, {175.8F, 106.3F}}},
                {0.6F, {{164.0F, 48.0F}, {166.0F, 53.0F}, {168.0F, 61.0F}, {168.5F, 68.0F}, {170.5F, 77.0F}, {172.8F, 84.8F}}},
                {0.6F, {{155.5F, 13.0F}, {155.5F, 21.7F}, {157.5F, 28.0F}}},
                {0.6F, {{143.5F, 46.0F}, {147.8F, 48.6F}, {147.4F, 57.8F}, {149.7F, 63.2F}, {152.0F, 65.0F}}},
                {0.6F, {{160.8F, 102.5F}, {152.8F, 112.5F}, {150.0F, 121.7F}}},
                {0.7F, {{134.0F, 12.5F}, {139.0F, 14.0F}, {150.5F, 14.0F}, {158.2F, 12.5F}, {169.7F, 11.3F}, {177.4F, 10.0F}, {183.0F, 13.0F},
                    {188.0F, 14.0F}}}};
            p.Packed = std::make_shared<const Plant>(std::move(other));
            list.push_back(p);
        }
        for (const uint64_t texture : {0xF2C95B52FAF85F63ULL, 0x30DE1DAB37428A56ULL, 0xCBE3D00396AA05D8ULL}) {   // the Forest Temple's halls
            Plant p = hanging(texture, 1.3);
            p.Shape = LeafShape::Heart;
            p.Where = {{0.36F, 0.78F, 0.0F, 0.52F}, {0.78F, 1.0F, 0.0F, 0.66F}};
            if (texture != 0xF2C95B52FAF85F63ULL) p.Where.push_back({0.0F, 1.0F, 0.50F, 1.0F});
            if (texture == 0x30DE1DAB37428A56ULL) p.Where.erase(p.Where.begin());   // (sprigs and flowers there)
            list.push_back(p);
        }
        {
            Plant p = hanging(0xAA08E71424836BDDULL, 1.30);      // under a platform in the forest
            p.Shape = LeafShape::Oval, p.LeafSize = 2.5, p.Extra = 0.3, p.Step = 5.0, p.Shoot = 13.0, p.Smallest = 1.3, p.Apart = 3.4;
            p.Least = 0.42, p.Most = 0.8, p.Sides = 5, p.Sway = 1.8, p.Droop = 0.25, p.Spread = 0.75, p.Links = 17.0;
            p.Where = {{0.5F, 1.0F, 0.0F, 1.0F}};
            list.push_back(p);
        }
        for (const uint64_t texture : {0x61D5C5D91A449C49ULL, 0xED5E98EF8605D8D5ULL}) {   // the Lost Woods, the meadow and the grottos
            Plant p = hanging(texture, 1.32);
            p.LeafSize = 1.9, p.Extra = 0.2, p.Step = 5.0, p.Shoot = 9.0, p.Apart = 4.0, p.Smallest = 1.3, p.Most = 0.8, p.Sides = 5;
            p.Shape = LeafShape::Heart;
            p.Where = {{0.36F, 0.70F, 0.0F, 0.50F}, {0.79F, 1.0F, 0.0F, 0.625F}};   // strands
            p.Reach = 45.0, p.Carry = 45.0;   // (many hang out of the treetops, where nothing is solid)
            p.Ground = {{0.0F, 0.75F, 0.70F, 1.0F}, {0.755F, 1.0F, 0.63F, 1.0F}};   // sprigs, ferns
            p.Stands = ForestUndergrowth();
            list.push_back(p);
        }
        for (const auto &[texture, green] : {std::pair{0x80E1133A25A82CE2ULL, 1.45}, std::pair{0xF2A50D7C8B1562FEULL, 1.22}, std::pair{0x21C537E3E272B1E2ULL, 1.45}}) {
            Plant p = hanging(texture, green);                   // garlands and single vines outdoors
            p.LeafSize = 1.9, p.Extra = 0.25, p.Shoot = 7.0, p.Apart = 4.0, p.Smallest = 1.3;
            if (texture == 0x80E1133A25A82CE2ULL) p.Most = 1.7, p.Stem = 1.0, p.Sides = 6;
            if (texture == 0xF2A50D7C8B1562FEULL) p.Shoot = 17.0, p.Stem = 0.6, p.Most = 0.5, p.Least = 0.3, p.Bark = 1.05, p.LeafSize = 2.0, p.Extra = 0.15, p.Shape = LeafShape::Star, p.Dark = 0.8;
            if (texture == 0x21C537E3E272B1E2ULL) p.Apart = 3.0, p.Smallest = 1.1, p.Extra = 0.5, p.Least = 0.24, p.Most = 0.42, p.Bark = 1.4, p.Fills = 1.9;
            if (texture == 0xF2A50D7C8B1562FEULL) {
                p.InSolid = true;
                Plant other = p;
                other.Green = 1.12, other.Bark = 1.12, other.Shoot = 12.0, other.Apart = 3.2, other.Smallest = 1.0, other.Largest = 2.6;
                other.LeafSize = 1.8, other.Extra = 0.0, other.Stem = 0.6, other.Reach = 3.0, other.FreeEnds = true, other.Beside = 1.3, other.Least = 0.26, other.Most = 0.45, other.Dark = 1.0;
                p.Packed = std::make_shared<const Plant>(std::move(other));
            }
            list.push_back(p);
        }
        for (const auto &[texture, green] : {std::pair{0xD57C80654D3AEDCDULL, 1.0}, std::pair{0x8E61D75BED692BE7ULL, 0.86}}) {
            Plant p = climbing(texture, green);                  // thick with leaves
            p.LeafSize = 1.75, p.Extra = 0.45, p.Apart = 3.8, p.Smallest = 1.5, p.Step = 5.0, p.Shoot = 9.0, p.Sides = 4, p.Most = 0.5, p.Bark = green;
            p.Climbs = false, p.Sway = 1.6, p.Reach = 40.0, p.Light = 1.05, p.Extra = 0.6, p.Most = 0.8, p.Least = 0.42;
            p.Dark = texture == 0xD57C80654D3AEDCDULL ? 0.42 : 0.5;
            if (texture == 0x8E61D75BED692BE7ULL) p.PackGreen = 0.42;
            if (texture == 0xD57C80654D3AEDCDULL) p.Painted = {
                {9.7F, 10.7F, 2.4F, 19.2F, 5.6F}, {13.0F, 4.0F, 5.6F, 10.4F, 5.9F}, {18.5F, 4.1F, 22.2F, 11.5F, 6.8F},
                {25.3F, 4.5F, 31.2F, 8.5F, 5.7F}, {12.5F, 10.7F, 15.9F, 19.5F, 5.9F}, {22.4F, 11.2F, 28.6F, 18.9F, 6.1F},
                {39.1F, 7.4F, 33.2F, 18.1F, 7.2F}, {45.0F, 8.6F, 47.9F, 18.8F, 7.4F}, {49.9F, 9.0F, 59.0F, 15.3F, 5.2F},
                {18.0F, 21.6F, 23.3F, 30.7F, 8.8F}, {42.0F, 18.5F, 39.0F, 27.3F, 6.7F}, {49.8F, 20.2F, 54.9F, 29.7F, 7.4F},
                {54.8F, 17.7F, 60.2F, 25.3F, 5.7F}, {11.3F, 27.6F, 4.2F, 35.6F, 6.3F}, {15.0F, 27.9F, 17.0F, 38.9F, 8.2F},
                {23.8F, 30.7F, 23.5F, 41.7F, 8.6F}, {32.8F, 33.9F, 40.0F, 40.6F, 6.3F}, {45.9F, 31.6F, 42.0F, 40.3F, 7.5F},
                {37.4F, 27.7F, 40.0F, 36.7F, 6.2F}, {50.6F, 34.1F, 57.4F, 42.9F, 5.8F}, {26.8F, 38.8F, 31.8F, 46.7F, 7.8F},
                {46.3F, 37.5F, 48.8F, 45.7F, 6.0F}, {13.4F, 42.6F, 10.3F, 51.9F, 6.4F}, {20.6F, 41.5F, 23.7F, 51.1F, 5.2F},
                {8.1F, 52.1F, 2.0F, 60.0F, 6.0F}, {49.3F, 48.0F, 56.9F, 53.6F, 5.4F}, {39.4F, 48.8F, 35.6F, 57.2F, 7.0F},
                {34.7F, 51.1F, 26.2F, 54.9F, 4.5F}, {45.4F, 50.0F, 47.5F, 59.4F, 7.0F}, {13.3F, 55.6F, 10.4F, 65.1F, 7.4F},
                {18.9F, 54.1F, 24.5F, 62.3F, 6.4F}, {20.7F, 61.9F, 22.9F, 70.9F, 7.4F}, {32.3F, 60.6F, 29.6F, 69.0F, 7.1F},
                {53.0F, 59.7F, 57.9F, 66.4F, 4.8F}, {39.2F, 61.4F, 41.3F, 72.3F, 7.4F}, {45.3F, 60.3F, 52.4F, 70.8F, 7.4F},
                {12.7F, 70.3F, 6.2F, 76.5F, 4.7F}, {17.1F, 70.3F, 18.1F, 81.3F, 8.6F}, {26.2F, 70.5F, 31.2F, 80.5F, 7.5F},
                {33.3F, 68.5F, 38.3F, 78.6F, 8.6F}, {44.3F, 67.7F, 49.9F, 74.5F, 5.7F}, {40.6F, 73.9F, 45.1F, 84.4F, 6.4F},
                {13.1F, 85.9F, 5.2F, 91.5F, 4.6F}, {17.8F, 88.5F, 10.4F, 96.9F, 6.4F}, {22.1F, 90.0F, 23.7F, 97.9F, 7.0F},
                {34.8F, 86.1F, 43.7F, 91.8F, 4.9F}, {28.4F, 88.4F, 36.4F, 95.1F, 5.4F}, {18.2F, 96.7F, 14.8F, 106.7F, 5.9F},
                {33.0F, 97.6F, 36.7F, 106.7F, 6.3F}, {25.6F, 100.4F, 31.3F, 109.6F, 7.7F}, {22.8F, 109.3F, 18.5F, 118.2F, 6.2F},
                {28.5F, 112.5F, 31.6F, 121.0F, 6.5F}, {25.3F, 114.5F, 22.0F, 125.7F, 6.2F}};
            else p.Painted = {
                {16.6F, 9.3F, 9.5F, 19.6F, 10.4F}, {29.6F, 6.4F, 27.8F, 18.4F, 10.8F}, {49.1F, 9.8F, 58.6F, 17.4F, 8.4F},
                {21.4F, 18.9F, 16.0F, 30.8F, 8.6F}, {35.8F, 13.7F, 39.0F, 25.9F, 9.5F}, {44.2F, 18.4F, 49.2F, 30.3F, 10.2F},
                {32.7F, 22.2F, 32.2F, 33.4F, 11.0F}, {20.7F, 29.5F, 7.8F, 36.2F, 6.5F}, {30.2F, 32.2F, 22.6F, 44.2F, 10.7F},
                {39.8F, 29.7F, 49.0F, 38.5F, 9.2F}, {21.4F, 40.2F, 16.0F, 47.5F, 8.0F}, {18.0F, 45.7F, 6.8F, 56.3F, 9.6F},
                {33.2F, 41.5F, 26.6F, 56.0F, 9.7F}, {49.5F, 40.4F, 59.5F, 49.2F, 9.3F}, {43.7F, 44.3F, 40.8F, 57.2F, 10.5F},
                {32.2F, 53.0F, 33.0F, 65.0F, 10.9F}, {16.0F, 56.1F, 5.1F, 63.4F, 7.1F}, {40.5F, 55.6F, 44.3F, 66.3F, 9.0F},
                {24.4F, 59.2F, 17.7F, 69.9F, 9.9F}, {29.8F, 64.2F, 28.9F, 80.6F, 11.0F}, {44.5F, 64.9F, 54.2F, 73.4F, 7.5F},
                {18.0F, 71.9F, 10.1F, 86.4F, 8.5F}, {39.4F, 65.7F, 39.8F, 76.8F, 9.5F}, {37.9F, 75.1F, 43.6F, 87.7F, 9.3F},
                {32.1F, 77.0F, 32.1F, 87.6F, 10.5F}, {47.4F, 81.8F, 50.7F, 94.2F, 7.5F}, {23.1F, 84.0F, 18.6F, 95.1F, 9.7F},
                {32.9F, 85.6F, 32.1F, 97.7F, 11.0F}, {17.4F, 93.8F, 9.5F, 107.0F, 9.0F}, {30.0F, 96.4F, 21.3F, 109.5F, 10.7F},
                {41.7F, 93.4F, 46.6F, 104.1F, 10.0F}, {34.6F, 102.1F, 46.2F, 110.0F, 7.8F}, {30.9F, 106.5F, 23.9F, 118.6F, 7.8F},
                {34.0F, 114.4F, 38.0F, 125.0F, 10.4F}};
            Plant other = p;
            other.Painted.clear();
            if (texture == 0xD57C80654D3AEDCDULL) {
                p.Front = other.Front = true, p.Sway = other.Sway = 2.4, p.Reach = other.Reach = 9.0, other.FreeEnds = true;
                other.Shape = LeafShape::Heart, other.Green = 1.12, other.Bark = 1.12, other.Shoot = 14.0, other.Apart = 2.7, other.Smallest = 1.2;
                other.LeafSize = 2.05, other.Extra = 0.95, other.Largest = 3.2, other.Stem = 0.6, other.Least = 0.4, other.Most = 0.8, other.Dark = 1.0, other.Sides = 6;
            } else {
                other.Climbs = true, other.Shape = LeafShape::Star, other.Sway = 3.6, other.Green = other.Bark = 0.42;
                other.Shoot = 9.0, other.Apart = 2.5, other.Smallest = 0.9, other.Largest = 1.75, other.LeafSize = 1.75, other.Extra = 0.3;
                other.Stem = 0.5, other.Least = 0.22, other.Most = 0.45;
            }
            p.Packed = std::make_shared<const Plant>(std::move(other));
            list.push_back(p);
        }
        return list;
    }());   // (for as long as the program runs: other threads read it)
    return plants;
}

namespace Detail {

// Things by the boxes they lie in, to look up what is near a place
class Boxes {
public:
    explicit Boxes(double size) : Size(size) {}
    void Put(uint32_t id, const V3 &low, const V3 &high) {
        std::array<int, 3> a{}, b{};
        for (size_t k = 0; k < 3U; ++k) a[k] = Cell(low[k]), b[k] = Cell(high[k]);
        for (int x = a[0]; x <= b[0]; ++x)
            for (int y = a[1]; y <= b[1]; ++y)
                for (int z = a[2]; z <= b[2]; ++z) Cells[Key(x, y, z)].push_back(id);
        if (id >= Seen.size()) Seen.resize(static_cast<size_t>(id) + 1U, 0U);
    }
    template <class Each> void Around(const V3 &p, double reach, Each &&each) const {
        ++Stamp;
        for (int x = Cell(p[0] - reach); x <= Cell(p[0] + reach); ++x)
            for (int y = Cell(p[1] - reach); y <= Cell(p[1] + reach); ++y)
                for (int z = Cell(p[2] - reach); z <= Cell(p[2] + reach); ++z) {
                    const auto found = Cells.find(Key(x, y, z));
                    if (found == Cells.end()) continue;
                    for (const uint32_t id : found->second)
                        if (Seen[id] != Stamp) Seen[id] = Stamp, each(id);
                }
    }

private:
    int Cell(double at) const { return static_cast<int>(std::floor(at / Size)); }
    static uint64_t Key(int x, int y, int z) {
        return (static_cast<uint64_t>(x & 0x1FFFFF) << 42U) | (static_cast<uint64_t>(y & 0x1FFFFF) << 21U) | static_cast<uint64_t>(z & 0x1FFFFF);
    }
    double Size;
    std::unordered_map<uint64_t, std::vector<uint32_t>> Cells;
    mutable std::vector<uint32_t> Seen;
    mutable uint32_t Stamp = 0U;
};

inline V3 Closest(const V3 &p, const V3 &a, const V3 &b, const V3 &c) {
    const V3 ab = Add(b, a, -1.0), ac = Add(c, a, -1.0), ap = Add(p, a, -1.0);
    const double d1 = Dot(ab, ap), d2 = Dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) return a;
    const V3 bp = Add(p, b, -1.0);
    const double d3 = Dot(ab, bp), d4 = Dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) return b;
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return Add(a, ab, d1 / (d1 - d3));
    const V3 cp = Add(p, c, -1.0);
    const double d5 = Dot(ab, cp), d6 = Dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) return c;
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return Add(a, ac, d2 / (d2 - d6));
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && d4 - d3 >= 0.0 && d5 - d6 >= 0.0) return Add(b, Add(c, b, -1.0), (d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const double all = 1.0 / (va + vb + vc);
    return Add(Add(a, ab, vb * all), ac, vc * all);
}

// The room's own solid surfaces: the nearest place on them
struct Room {
    struct Touch {
        double Far = 0.0;
        V3 At{}, Normal{};
    };
    std::vector<std::array<V3, 3>> Faces;
    Boxes Where{64.0};
    explicit Room(std::span<const Surface> surfaces) {
        for (const Surface &surface : surfaces) {
            std::array<V3, 3> face{};
            V3 low{1.0e9, 1.0e9, 1.0e9}, high{-1.0e9, -1.0e9, -1.0e9};
            for (size_t i = 0; i < 3U; ++i)
                for (size_t k = 0; k < 3U; ++k)
                    face[i][k] = surface[i][k], low[k] = std::min(low[k], face[i][k]), high[k] = std::max(high[k], face[i][k]);
            if (Length(Cross(Add(face[1], face[0], -1.0), Add(face[2], face[0], -1.0))) < 1.0e-6) continue;
            Where.Put(static_cast<uint32_t>(Faces.size()), low, high);
            Faces.push_back(face);
        }
    }
    // above: only what is no lower than the place itself
    std::optional<Touch> Near(const V3 &p, double reach, bool above = false) const {
        for (double look = std::min(reach, 16.0);; look = std::min(reach, look * 3.0)) {
            Touch best;
            best.Far = look;
            bool found = false;
            Where.Around(p, look, [&](uint32_t id) {
                const auto &f = Faces[id];
                const V3 q = Closest(p, f[0], f[1], f[2]);
                const double distant = Between(p, q);
                if (distant > best.Far || (above && q[1] < p[1] - 3.0)) return;
                best = {distant, q, Unit(Cross(Add(f[1], f[0], -1.0), Add(f[2], f[0], -1.0)))};
                found = true;
            });
            if (found) return best;
            if (look >= reach) return std::nullopt;
        }
    }
};

// A larger picture at the size of the game's own
inline Picture Reduced(const Picture &from, int width, int height) {
    Picture to{width, height, std::vector<uint8_t>(static_cast<size_t>(width) * height * 4U)};
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const int left = x * from.Width / width, right = std::max((x + 1) * from.Width / width, left + 1);
            const int top = y * from.Height / height, below = std::max((y + 1) * from.Height / height, top + 1);
            std::array<double, 4> sum{};
            for (int b = top; b < below; ++b)
                for (int a = left; a < right; ++a) {
                    const uint8_t *texel = from.Texel(a, b);
                    for (size_t k = 0; k < 3U; ++k) sum[k] += static_cast<double>(texel[k]) * texel[3];
                    sum[3] += texel[3];
                }
            uint8_t *made = &to.Rgba[(static_cast<size_t>(y) * width + x) * 4U];
            for (size_t k = 0; k < 3U; ++k) made[k] = static_cast<uint8_t>(sum[k] / std::max(sum[3], 1.0));
            made[3] = sum[3] > 100.0 * (right - left) * (below - top) ? 255U : 0U;
        }
    return to;
}

inline double ToRed(const uint8_t *texel) { return std::min(texel[1] / std::max<double>(texel[0], 1.0), 3.0); }

// ---- A sheet of leaves and bark -------------------------------------------------------------------
// The picture's own leaves are a few texels each: a model's would be one plain colour. Eight leaves, two by four, and a
// strip of bark beside them are painted instead, in the colours the picture has.
constexpr double kBarkFrom = 0.875;
constexpr int kLeavesPainted = 8;
// A place on a leaf: along it from 0 to 1, across it from -0.5 to 0.5; a little is painted past its edges
inline V2 OnLeaf(int leaf, double along, double across) {
    return {(leaf % 2 + (along + 0.10) / 1.20) * kBarkFrom / 2.0, (leaf / 2 + (across + 0.58) / 1.16) / 4.0};
}
inline bool HasSheet(const Plant &how) { return how.Green < 90.0; }
// What each kind of plant in a picture wears of its sheet - strands, and each part of its ground -: which leaves, and
// which strip of the bark
constexpr int kKinds = 3;
struct Wears {
    int Leaf = 0, Leaves = kLeavesPainted;
    double From = kBarkFrom, Wide = 1.0 - kBarkFrom;
};
inline Wears WearsOf(const Plant &how, int kind) {
    if (how.Stands.empty()) return {};
    constexpr double wide = (1.0 - kBarkFrom) / kKinds;
    return {kind == 0 ? 0 : 2 + 2 * kind, kind == 0 ? 4 : 2, kBarkFrom + wide * kind, wide};
}

// Smooth noise, the same past every "round" cells down
struct Grain {
    uint32_t Seed = 0U;
    double At(int x, int y) const {
        uint32_t h = Seed ^ (static_cast<uint32_t>(x) * 0x9E3779B1U) ^ (static_cast<uint32_t>(y) * 0x85EBCA77U);
        h ^= h >> 15U, h *= 0x2C1B3C6DU, h ^= h >> 12U, h *= 0x297A2D39U, h ^= h >> 15U;
        return static_cast<double>(h & 0xFFFFU) / 65535.0 * 2.0 - 1.0;
    }
    double operator()(double x, double y, int round = 0) const {
        const double fx = std::floor(x), fy = std::floor(y), u = x - fx, v = y - fy, a = u * u * (3.0 - 2.0 * u), b = v * v * (3.0 - 2.0 * v);
        const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
        const auto row = [&](int j) { return round > 0 ? ((j % round) + round) % round : j; };
        const double top = At(ix, row(iy)) * (1.0 - a) + At(ix + 1, row(iy)) * a, low = At(ix, row(iy + 1)) * (1.0 - a) + At(ix + 1, row(iy + 1)) * a;
        return top * (1.0 - b) + low * b;
    }
};
// Colours of the picture from its dark ones to its light ones
struct Tones {
    std::array<V3, 4> Of{};
    V3 Lit{};                  // the lighter half of them, on average
    std::array<V3, 2> Lean{};  // how its redder half and its greener half differ from the whole
    size_t Count = 0U;
    V3 At(double light) const {
        const double x = std::clamp(light, 0.0, 1.0) * 3.0;
        const auto i = static_cast<size_t>(std::min(x, 2.0));
        const double k = x - static_cast<double>(i);
        return Add(Scale(Of[i], 1.0 - k), Of[i + 1U], k);
    }
};
using Parts = std::vector<std::array<float, 4>>;
inline std::array<Tones, 2> TonesOf(const Parts &where, const Picture &picture, double green) {   // its leaves', its stems'
    std::array<std::vector<std::pair<int, V3>>, 2> found;
    const int step = std::max(1, std::max(picture.Width, picture.Height) / 256);
    for (int y = 0; y < picture.Height; y += step)
        for (int x = 0; x < picture.Width; x += step) {
            const uint8_t *texel = picture.Texel(x, y);
            const double s = (x + 0.5) / picture.Width, t = (y + 0.5) / picture.Height;
            if (texel[3] <= 200 || (!where.empty() && std::none_of(where.begin(), where.end(), [&](const auto &r) { return s >= r[0] && s <= r[1] && t >= r[2] && t <= r[3]; }))) continue;
            found[ToRed(texel) > green ? 0U : 1U].push_back(
                {texel[0] + texel[1] + texel[2], {static_cast<double>(texel[0]), static_cast<double>(texel[1]), static_cast<double>(texel[2])}});
        }
    std::array<Tones, 2> made;
    for (size_t kind = 0; kind < 2U; ++kind) {
        auto &list = found[kind];
        made[kind].Count = list.size();
        if (list.empty()) continue;
        std::sort(list.begin(), list.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        static constexpr double kFrom[4] = {0.16, 0.46, 0.72, 0.93}, kTo[4] = {0.30, 0.62, 0.86, 0.995};
        for (size_t tone = 0; tone < 4U; ++tone) {
            const auto from = std::min(static_cast<size_t>(kFrom[tone] * static_cast<double>(list.size())), list.size() - 1U);
            const auto to = std::clamp(static_cast<size_t>(kTo[tone] * static_cast<double>(list.size())), from + 1U, list.size());
            for (size_t i = from; i < to; ++i) made[kind].Of[tone] = Add(made[kind].Of[tone], list[i].second, 1.0 / static_cast<double>(to - from));
        }
        for (size_t i = list.size() / 2U; i < list.size(); ++i) made[kind].Lit = Add(made[kind].Lit, list[i].second, 1.0 / static_cast<double>(list.size() - list.size() / 2U));
        const auto red = [](const V3 &c) { return c[1] / std::max(c[0], 1.0); };
        std::sort(list.begin(), list.end(), [&](const auto &a, const auto &b) { return red(a.second) < red(b.second); });
        const auto part = [&](size_t from, size_t to) {
            V3 sum{};
            for (size_t i = from; i < to; ++i) sum = Add(sum, list[i].second, 1.0 / static_cast<double>(to - from));
            const double light = std::max(sum[0] + sum[1] + sum[2], 1.0);
            return Scale(sum, 1.0 / light);
        };
        const size_t third = list.size() / 3U;
        if (third > 0U) {
            const V3 whole = part(0U, list.size());
            made[kind].Lean = {Add(part(0U, third), whole, -1.0), Add(part(list.size() - third, list.size()), whole, -1.0)};
        }
    }
    return made;
}
// Of a small plant's part of the picture all is leaf: its stem is as green
inline std::array<Tones, 2> TonesOf(const Plant &how, const Picture &picture, double green, int kind) {
    if (kind == 0) return TonesOf(how.Where, picture, green);
    auto made = TonesOf(Parts{how.Ground[static_cast<size_t>(kind) - 1U]}, picture, 0.0);
    made[1] = made[0];
    return made;
}
// The colour of a leaf at a place on it: a lit half and a shaded one, a pale rib, veins with the blade raised between them
inline V3 LeafPaint(const Tones &tones, int leaf, double along, double across) {
    const Grain grain{0x51ED270BU + static_cast<uint32_t>(leaf) * 7919U};
    const double hand = across >= 0.0 ? 1.0 : -1.0, lit = leaf % 2 == 0 ? hand : -hand;
    across += 0.010 * std::sin(along * 5.0 + leaf);
    const double out = std::abs(across), wander = grain(along * 5.0, across * 6.0) * 0.12;
    const double rank = (along - 0.62 * out - 0.75 * out * out) / 0.155 + 0.5 * (hand > 0.0 ? 1.0 : 0.62) + wander + leaf * 0.21;
    const double off = rank - std::floor(rank), beside = std::min(off, 1.0 - off);
    const double fades = std::clamp(1.0 - out * 1.5, 0.0, 1.0) * std::clamp((1.02 - along) * 5.0, 0.0, 1.0) * std::clamp((along + 0.02) * 9.0, 0.0, 1.0);
    double light = 0.47 + 0.13 * lit * std::min(out * 14.0, 1.0);
    light += 0.13 * std::sin((off - 0.18) * 2.0 * std::numbers::pi) * std::min(out * 8.0, 1.0) * (0.35 + 0.65 * fades);   // raised between the veins
    light -= 0.20 * std::clamp(1.0 - (along + 0.04) / 0.30, 0.0, 1.0);
    light += 0.19 * std::clamp((out - 0.10) / 0.34, 0.0, 1.0) * (0.6 + 0.4 * lit);
    light += 0.10 * grain(along * 4.0 + 9.0, across * 4.0) + 0.075 * grain(along * 15.0, across * 15.0 + 5.0) + 0.05 * grain(along * 46.0, across * 40.0);
    light -= 0.10 * std::exp(-out / 0.030);   // the fold beside the rib
    V3 colour = tones.At(light);
    const V3 pale = Add(Scale(tones.Of[3], 0.80), V3{255.0, 250.0, 190.0}, 0.17);
    const double vein = fades * 0.42 * std::exp(-std::pow(beside / 0.075, 2.0));
    const double wide = 0.019 * (1.15 - 0.85 * std::clamp(along, 0.0, 1.0)), rib = 0.78 * std::exp(-std::pow(out / wide, 2.0)) * std::clamp((1.0 - along) * 8.0, 0.0, 1.0);
    colour = Mix(colour, pale, std::max(vein, rib));
    // No two leaves are quite alike: some are redder, some greener, as the picture's own are
    static constexpr double kLean[kLeavesPainted] = {0.0, 0.7, -0.8, 0.3, -0.35, 1.0, -1.0, -0.1}, kLight[kLeavesPainted] = {1.0, 0.94, 1.06, 1.03, 0.92, 1.0, 1.05, 0.98};
    colour = Scale(Add(colour, tones.Lean[kLean[leaf] < 0.0 ? 1U : 0U], std::abs(kLean[leaf]) * 0.6 * (colour[0] + colour[1] + colour[2])), kLight[leaf]);
    const double worn = std::clamp((grain(along * 7.0 + 31.0, across * 7.0) - 0.62) * 4.0, 0.0, 1.0) * (leaf % 3 == 1 ? 0.35 : 0.12);
    return Mix(colour, V3{colour[0] * 1.12, colour[1] * 0.86, colour[2] * 0.62}, worn);
}
// Bark, lighter down its middle: fibres along it
inline V3 BarkPaint(const Tones &tones, double across, double down) {
    const Grain grain{0x1B873593U};
    const double warp = grain(across * 2.0, down * 6.0, 6) * 0.10;
    double light = 0.42 + 0.20 * (1.0 - std::pow(2.0 * across - 1.0, 2.0));
    light += 0.26 * grain((across + warp) * 9.0, down * 10.0, 10) + 0.15 * grain((across + warp) * 22.0, down * 22.0, 22) + 0.07 * grain(across * 30.0, down * 120.0, 120);
    light -= 0.30 * std::clamp((grain((across + warp) * 5.0 + 40.0, down * 5.0, 5) - 0.45) * 4.0, 0.0, 1.0);
    return tones.At(light);
}
// A plant painted on a wall, cut out of its picture: for its colours its leaves and stems, for its outline the stems
// alone, drawn so much wider that the thinnest are whole. Across: the texels of the game's own picture.
constexpr double kDrawnWider = 0.45;
inline Picture CutOut(const Plant &how, const Picture &picture, int across, bool outline) {
    Picture made = picture;
    for (size_t i = 3U; i < made.Rgba.size(); i += 4U) made.Rgba[i] = 0U;
    const double texel = static_cast<double>(across) / picture.Width;
    const auto mark = [&](const V2 &a, const V2 &b, double from, double to) {
        const double reach = std::max(from, to) + 1.0;
        const V2 way{b[0] - a[0], b[1] - a[1]};
        const double square = std::max(way[0] * way[0] + way[1] * way[1], 1.0e-9);
        const auto first = [&](size_t k) { return std::max(0, static_cast<int>((std::min(a[k], b[k]) - reach) / texel)); };
        const auto last = [&](size_t k, int size) { return std::min(size - 1, static_cast<int>((std::max(a[k], b[k]) + reach) / texel)); };
        for (int y = first(1U); y <= last(1U, picture.Height); ++y)
            for (int x = first(0U); x <= last(0U, picture.Width); ++x) {
                const V2 p{(x + 0.5) * texel - a[0], (y + 0.5) * texel - a[1]};
                const double along = std::clamp((p[0] * way[0] + p[1] * way[1]) / square, 0.0, 1.0);
                const double inside = from + (to - from) * along - std::hypot(p[0] - way[0] * along, p[1] - way[1] * along);
                const double solid = outline ? std::clamp(100.0 + 150.0 * inside, 0.0, 255.0) : inside > 0.0 ? 255.0 : 0.0;
                uint8_t &alpha = made.Rgba[(static_cast<size_t>(y) * static_cast<size_t>(picture.Width) + static_cast<size_t>(x)) * 4U + 3U];
                alpha = std::max(alpha, static_cast<uint8_t>(solid));
            }
    };
    for (const PaintedStem &strand : how.Strands) {
        const auto &p = strand.Along;
        const double wide = outline ? strand.Radius + kDrawnWider : strand.Radius * 0.7;
        V2 before{p.front()[0], p.front()[1]};
        for (size_t i = 0; i + 1U < p.size(); ++i)
            for (int part = 1; part <= 6; ++part) {   // round through its points
                const auto &a = p[i > 0U ? i - 1U : 0U], &b = p[i], &c = p[i + 1U], &d = p[std::min(i + 2U, p.size() - 1U)];
                const double u = part / 6.0;
                V2 next{};
                for (size_t k = 0; k < 2U; ++k)
                    next[k] = 0.5 * (2.0 * b[k] + (c[k] - a[k]) * u + (2.0 * a[k] - 5.0 * b[k] + 4.0 * c[k] - d[k]) * u * u + (3.0 * b[k] - a[k] - 3.0 * c[k] + d[k]) * u * u * u);
                mark(before, next, wide, wide);
                before = next;
            }
    }
    if (!outline)
        for (const auto &leaf : how.Painted) mark({leaf[0], leaf[1]}, {leaf[2], leaf[3]}, leaf[4] * 0.36, leaf[4] * 0.12);
    return made;
}
// In the pack's colours if it paints leaves there, else in the game's own
inline Picture PaintSheet(const Plant &plant, const Picture &game, const Picture &pack) {
    if (!game.Valid()) return {};
    if (!plant.Strands.empty()) {
        const Plant &shown = pack.Valid() && plant.Packed != nullptr ? *plant.Packed : plant;
        Plant cut = shown;
        cut.Strands.clear(), cut.Packed = nullptr;
        return PaintSheet(cut, CutOut(plant, game, game.Width, false), pack.Valid() ? CutOut(shown, pack, game.Width, false) : Picture{});
    }
    const bool fine = pack.Valid();
    const Plant &how = fine && plant.Packed != nullptr ? *plant.Packed : plant;
    const int kinds = how.Stands.empty() ? 1 : std::min(static_cast<int>(how.Ground.size()) + 1, kKinds);
    std::array<std::array<Tones, 2>, kKinds> all;
    std::array<double, kKinds> levels{};
    for (int kind = 0; kind < kinds; ++kind) {
        auto &tones = all[static_cast<size_t>(kind)];
        tones = TonesOf(how, game, how.Green, kind);
        if (fine) {
            const auto own = TonesOf(how, pack, how.PackGreen > 0.0 ? how.PackGreen : how.Green, kind);
            const size_t count = own[0].Count + own[1].Count;
            if (own[0].Count * 12U > count) tones[0] = own[0];
            if (own[1].Count * 50U > count) tones[1] = own[1];
        }
        if (tones[0].Count == 0U) return {};
        if (tones[1].Count <= 20U) tones[1] = tones[0];
        // Seen from afar it is as light as the leaves it stands for
        const Wears wears = WearsOf(how, kind);
        double level = 0.0;
        for (int leaf = wears.Leaf; leaf < wears.Leaf + wears.Leaves; ++leaf)
            for (int i = 0; i < 24; ++i)
                for (int j = 0; j < 16; ++j) {
                    const double along = (i + 0.5) / 24.0, wide = 0.42 * std::sin(std::numbers::pi * std::pow(along, 0.7));
                    const V3 colour = LeafPaint(tones[0], leaf, along, ((j + 0.5) / 8.0 - 1.0) * wide);
                    level += (colour[0] + colour[1] + colour[2]) / (24.0 * 16.0 * wears.Leaves);
                }
        levels[static_cast<size_t>(kind)] = std::clamp((tones[0].Lit[0] + tones[0].Lit[1] + tones[0].Lit[2]) / std::max(level, 1.0), 0.8, 1.4);
    }
    Picture made;
    const int size = fine ? 512 : 256;
    made.Width = made.Height = size;
    made.Rgba.resize(static_cast<size_t>(size) * static_cast<size_t>(size) * 4U, 255U);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            V3 sum{};
            for (const double dy : {0.25, 0.75})
                for (const double dx : {0.25, 0.75}) {
                    const double s = (x + dx) / size, t = (y + dy) / size;
                    if (s >= kBarkFrom) {
                        const double strip = (s - kBarkFrom) / (1.0 - kBarkFrom) * (how.Stands.empty() ? 1 : kKinds);
                        const int kind = std::min(static_cast<int>(strip), kinds - 1);
                        sum = Add(sum, BarkPaint(all[static_cast<size_t>(kind)][1], strip - std::floor(strip), t), 0.25 * how.Dark);
                        continue;
                    }
                    const double column = s / kBarkFrom * 2.0, row = t * 4.0;
                    const int i = std::min(static_cast<int>(column), 1), j = std::min(static_cast<int>(row), 3);
                    const int leaf = j * 2 + i;
                    const auto kind = static_cast<size_t>(how.Stands.empty() || leaf < 4 ? 0 : std::min(leaf / 2 - 1, kinds - 1));
                    sum = Add(sum, LeafPaint(all[kind][0], leaf, (column - i) * 1.20 - 0.10, (row - j) * 1.16 - 0.58), 0.25 * how.Light * levels[kind]);
                }
            uint8_t *to = made.Rgba.data() + (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4U;
            for (size_t k = 0; k < 3U; ++k) to[k] = static_cast<uint8_t>(std::lround(std::clamp(sum[k], 0.0, 255.0)));
        }
    return made;
}

// Where a stem's colour is taken from, a strip along it, and what brings that to the painted average
struct Cloth {
    V2 Strip{}, Across{}, Along{};
    double Long = 9.0;   // texels of the card's that go once along it
    V3 Tint{1.0, 1.0, 1.0};
    std::array<double, kKinds> Lit{765.0, 765.0, 765.0};   // each kind's leaves' paint, on average
};
inline Cloth ClothOf(const Plant &how, const Picture &picture, Random &random) {
    if (HasSheet(how)) {
        const Wears wears = WearsOf(how, 0);
        const double in = 0.1 * wears.Wide;   // from the strip's edges
        Cloth cloth{.Strip = {wears.From + in, 0.0}, .Across = {wears.Wide - 2.0 * in, 0.0}, .Along = {0.0, 1.0}, .Long = 72.0};
        for (int kind = 1; kind < kKinds && !how.Stands.empty() && static_cast<size_t>(kind) <= how.Ground.size(); ++kind) {
            const V3 lit = TonesOf(how, picture, how.Green, kind)[0].Lit;
            cloth.Lit[static_cast<size_t>(kind)] = std::max(lit[0] + lit[1] + lit[2], 1.0);
        }
        return cloth;
    }
    const int w = picture.Width, h = picture.Height;
    const auto within = [&](double s, double t) {
        return how.Where.empty() || std::any_of(how.Where.begin(), how.Where.end(), [&](const auto &r) { return s >= r[0] && s <= r[1] && t >= r[2] && t <= r[3]; });
    };
    const auto mean = [&](auto &&wanted) {   // of the lighter half
        std::vector<std::pair<int, V3>> found;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const uint8_t *texel = picture.Texel(x, y);
                if (texel[3] > 200 && within((x + 0.5) / w, (y + 0.5) / h) && wanted(texel))
                    found.push_back({texel[0] + texel[1] + texel[2], {static_cast<double>(texel[0]), static_cast<double>(texel[1]), static_cast<double>(texel[2])}});
            }
        std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
        V3 sum{};
        const size_t half = (found.size() + 1U) / 2U;
        for (size_t i = 0; i < half; ++i) sum = Add(sum, found[i].second, 1.0 / static_cast<double>(half));
        return std::pair{found.size(), sum};
    };
    const auto leaf = mean([&](const uint8_t *texel) { return ToRed(texel) > how.Green; });
    auto stem = mean([&](const uint8_t *texel) { return ToRed(texel) <= how.Green; });
    if (stem.first <= 20U) stem = leaf;

    Cloth cloth;
    struct Window {
        double Score, S, T;
    };
    const auto windows = [&](int size, bool leaves, double green) {
        std::vector<Window> list;
        for (int y = 1; y + size < h; ++y)
            for (int x = 1; x + size < w; ++x) {
                if (!within(static_cast<double>(x) / w, static_cast<double>(y) / h) || !within(static_cast<double>(x + size) / w, static_cast<double>(y + size) / h)) continue;
                double light = 0.0, tone = 0.0;
                bool solid = true;
                for (int b = 0; b < size && solid; ++b)
                    for (int a = 0; a < size && solid; ++a) {
                        const uint8_t *texel = picture.Texel(x + a, y + b);
                        solid = texel[3] > 200, light += texel[0] + texel[1] + texel[2], tone += ToRed(texel);
                    }
                light /= 3.0 * size * size, tone /= size * size;
                if (solid && (tone > green) == leaves) list.push_back({light + (leaves ? tone * 20.0 : 0.0) + random.In(0.0, 6.0), (x + 0.5) / w, (y + 0.5) / h});
            }
        std::sort(list.begin(), list.end(), [](const Window &a, const Window &b) { return a.Score > b.Score; });
        return list;
    };
    // The best strip of bark, at any angle: solid, and light down its middle
    double best = -1.0e9;
    for (const double wide : {4.2, 3.15, 2.1, 1.26}) {
        constexpr double kLong = 9.0;
        for (int turn = -6; turn <= 6; ++turn) {
            const double angle = turn * std::numbers::pi / 18.0;
            const V2 across{std::cos(angle), std::sin(angle)}, along{-std::sin(angle), std::cos(angle)};
            for (int y = 4; y < h - 4; ++y)
                for (int x = 3; x < w - 3; ++x) {
                    if (picture.Texel(x, y)[3] <= 200 || !within(static_cast<double>(x) / w, static_cast<double>(y) / h)) continue;
                    double light[6][10], tone = 0.0;
                    bool solid = true;
                    for (int i = 0; i < 6 && solid; ++i)
                        for (int j = 0; j < 10 && solid; ++j) {
                            const double a = (i / 5.0 - 0.5) * wide, b = (j / 9.0 - 0.5) * kLong;
                            const int u = static_cast<int>(std::lround(x + a * across[0] + b * along[0])), v = static_cast<int>(std::lround(y + a * across[1] + b * along[1]));
                            solid = u >= 1 && v >= 1 && u < w - 1 && v < h - 1 && picture.Texel(u, v)[3] > 200;
                            if (!solid) break;
                            const uint8_t *texel = picture.Texel(u, v);
                            light[i][j] = (texel[0] + texel[1] + texel[2]) / 3.0, tone += ToRed(texel) / 60.0;
                        }
                    if (!solid || tone > how.Bark) continue;
                    double middle = 0.0, edge = 0.0, all = 0.0, spread = 0.0;
                    double row[10]{};
                    for (int j = 0; j < 10; ++j) {
                        middle += (light[2][j] + light[3][j]) / 20.0, edge += (light[0][j] + light[5][j]) / 20.0;
                        row[j] = (light[1][j] + light[2][j] + light[3][j] + light[4][j]) / 4.0, all += row[j] / 10.0;
                    }
                    for (const double value : row) spread += (value - all) * (value - all) / 10.0;
                    const double score = middle + 0.35 * (middle - edge) - 25.0 * std::max(tone - 1.3, 0.0) - 1.7 * std::sqrt(spread);
                    if (score <= best) continue;
                    best = score;
                    cloth.Strip = {(x + 0.5 - across[0] * wide / 2.0 - along[0] * kLong / 2.0) / w, (y + 0.5 - across[1] * wide / 2.0 - along[1] * kLong / 2.0) / h};
                    cloth.Across = {across[0] * wide / w, across[1] * wide / h}, cloth.Along = {along[0] * kLong / w, along[1] * kLong / h};
                }
        }
        if (best > -1.0e8) break;
    }
    if (best < -1.0e8) {   // no stem is wide enough: the plainest little window
        const auto list = windows(3, true, 0.0);
        if (!list.empty()) cloth.Strip = {list.back().S, list.back().T}, cloth.Across = {2.0 / w, 0.0}, cloth.Along = {0.0, 2.0 / h};
    }
    V3 strip{};
    for (const double a : {0.2, 0.5, 0.8})
        for (const double b : {0.1, 0.35, 0.6, 0.9}) {
            const uint8_t *texel = picture.Texel(static_cast<int>((cloth.Strip[0] + cloth.Across[0] * a + cloth.Along[0] * b) * w),
                                                 static_cast<int>((cloth.Strip[1] + cloth.Across[1] * a + cloth.Along[1] * b) * h));
            for (size_t k = 0; k < 3U; ++k) strip[k] += texel[k] / 12.0;
        }
    for (size_t k = 0; k < 3U; ++k) cloth.Tint[k] = std::clamp(stem.second[k] / std::max(strip[k], 8.0), 0.7, 1.28) * how.Dark;
    return cloth;
}

// A joining stem from a to b that leaves a along the way given
inline std::vector<V3> Bend(const V3 &a, const V3 &b, const V3 &along, double sag = 0.0, int most = 5) {
    const double distant = Between(a, b);
    V3 middle = Add(Scale(Add(a, b), 0.5), V3{0.0, -1.0, 0.0}, sag * distant);
    if (Length(along) > 1.0e-9) middle = Add(middle, Unit(along), distant * 0.22);
    const int count = std::max(3, std::min(most, static_cast<int>(distant / 2.0) + 2));
    std::vector<V3> path;
    for (int i = 0; i < count; ++i) {
        const double t = static_cast<double>(i) / (count - 1);
        path.push_back(Add(Add(Scale(a, (1.0 - t) * (1.0 - t)), middle, 2.0 * t * (1.0 - t)), b, t * t));
    }
    return path;
}

class Grower {
public:
    Grower(const Plant &how, const Picture &picture, const Picture &pack, const Room &room, bool twoSided) : How(how), Drawn(picture), Pack(pack), Around(room), TwoSided(twoSided) {}

    Result Grow(const std::vector<Triangle> &flat) {
        // The cards that show this plant, each once: one drawn again from behind is the same one
        std::vector<Triangle> shown;
        std::vector<size_t> number;
        std::vector<bool> standing;
        std::map<std::array<std::array<int, 3>, 3>, size_t> known;
        std::vector<std::pair<size_t, size_t>> again;
        for (size_t i = 0; i < flat.size(); ++i) {
            double s = 0.0, t = 0.0;
            std::array<std::array<int, 3>, 3> place{};
            for (size_t c = 0; c < 3U; ++c) {
                s += flat[i][c].St[0] / 3.0, t += flat[i][c].St[1] / 3.0;
                for (size_t k = 0; k < 3U; ++k) place[c][k] = static_cast<int>(std::lround(flat[i][c].Position[k] * 4.0F));
            }
            s -= std::floor(s), t -= std::floor(t);
            const auto among = [&](const auto &parts) { return std::any_of(parts.begin(), parts.end(), [&](const auto &r) { return s >= r[0] && s <= r[1] && t >= r[2] && t <= r[3]; }); };
            const bool stands = among(How.Ground);
            if (!stands && !How.Where.empty() && !among(How.Where)) continue;
            std::sort(place.begin(), place.end());
            const auto [at, fresh] = known.emplace(place, shown.size());
            if (!fresh) {
                again.push_back({i, at->second});
                continue;
            }
            shown.push_back(flat[i]), number.push_back(i), standing.push_back(stands);
        }
        Cards = Sheets(shown, -1.0e6F, 1.0e6F, -0.3);
        std::erase_if(Cards, [](const Sheet &sheet) { return !(sheet.Across > 1.0 && sheet.Down > 1.0); });
        if (Cards.empty()) return {};
        Own = ClothOf(How, Drawn, Lots);
        for (double &value : Phase) value = Lots.In(0.0, 6.28);
        for (size_t i = 0; i < Cards.size(); ++i) Face(i);
        const auto stands = [&](const Sheet &sheet) { return standing[sheet.Faces.front().Number]; };
        for (size_t i = 0; i < Cards.size(); ++i)
            if (!stands(Cards[i])) Read(i);
        if (!Stems.empty()) Hold(), Lead();
        if (!How.Stands.empty())
            for (size_t i = 0; i < Cards.size(); ++i)
                if (stands(Cards[i])) Stand(i);
        if (Paths.empty()) return {};

        // Cards near one another are one group
        Result result;
        std::map<std::array<int, 3>, size_t> cells;
        std::vector<size_t> group(Cards.size());
        for (size_t i = 0; i < Cards.size(); ++i) {
            const V3 middle = Cards[i].Middle();
            const std::array<int, 3> cell{static_cast<int>(std::floor(middle[0] / 600.0)), static_cast<int>(std::floor(middle[1] / 600.0)), static_cast<int>(std::floor(middle[2] / 600.0))};
            const auto [at, fresh] = cells.emplace(cell, result.Groups.size());
            if (fresh) result.Groups.emplace_back().Behind = How.Climbs;
            group[i] = at->second;
            for (const Sheet::Face &face : Cards[i].Faces) result.Groups[at->second].Far.push_back(number[face.Number]);
        }
        std::map<size_t, size_t> home;
        for (size_t g = 0; g < result.Groups.size(); ++g)
            for (const size_t f : result.Groups[g].Far) home.emplace(f, g);
        for (const auto &[copy, first] : again)
            if (const auto found = home.find(number[first]); found != home.end()) result.Groups[found->second].Far.push_back(copy);
        if (!How.Strands.empty())
            for (size_t i = 0; i < Cards.size(); ++i)
                for (const Sheet::Face &face : Cards[i].Faces) Shade(flat[number[face.Number]], result.Groups[group[i]].Backing);
        const std::vector<Attached> grown = Attach();
        const std::vector<bool> scrap = Scraps(grown);
        for (size_t i = 0; i < Paths.size(); ++i)
            if (!scrap[i]) Tube(result.Groups[group[Paths[i].Card]], Paths[i], How.Sides);
        Leaves(result, group, grown);
        return result;
    }

private:
    struct Place {
        V3 P{}, Colour{};
        size_t Card = 0U;
        double Radius = 0.0;
    };
    struct Stem {
        size_t A = 0U, B = 0U, Card = 0U;
        std::vector<V3> P, Colour;
        std::vector<double> R;
    };
    struct Leaf {
        V3 P{}, Colour{}, N{}, Under{};
        double Size = 1.0;
        size_t Card = 0U;
        int Kind = 0;
        const std::array<float, 5> *Paint = nullptr;           // of a painted one: which, the way it lies and across it,
        V3 Way{}, Side{};                                      // both as long as it is
    };
    struct Path {
        std::vector<V3> P, Colour;
        std::vector<double> R;
        size_t Card = 0U;
        bool Free = false;
        int Kind = 0;
    };
    struct Join {
        size_t From = 0U;
        V3 To{};
        double Radius = 0.3;
    };
    using Ends = std::vector<std::vector<std::pair<size_t, bool>>>;   // of each place: a stem, and whether its far end

    const Plant &How;
    const Picture &Drawn;
    const Picture &Pack;
    const Room &Around;
    bool TwoSided;
    Random Lots{0x1F123BB5U};
    std::vector<Sheet> Cards;
    std::vector<std::vector<std::array<V3, 3>>> Facings;   // each card's way of facing at its corners, evened out
    std::vector<double> Units;                             // of the game's, to a texel
    Cloth Own;
    double Phase[4]{};
    std::vector<Place> Places;
    std::vector<Stem> Stems;
    std::vector<Leaf> Buds;
    std::vector<Path> Paths;
    std::map<size_t, std::vector<V3>> Held;                // a place, and the way to it from the surface that holds it
    std::vector<Join> Joins;

    // The wall a plant is painted on: darker behind it, towards its edges as light as the wall beside it
    void Shade(const Triangle &face, std::vector<Corner> &to) const {
        constexpr int kParts = 12;
        const auto at = [&](int i, int j) {
            const float b = static_cast<float>(i) / kParts, c = static_cast<float>(j) / kParts, a = 1.0F - b - c;
            Corner corner = face[0];
            for (size_t k = 0; k < 3U; ++k) corner.Position[k] = a * face[0].Position[k] + b * face[1].Position[k] + c * face[2].Position[k];
            for (size_t k = 0; k < 2U; ++k) corner.St[k] = a * face[0].St[k] + b * face[1].St[k] + c * face[2].St[k];
            const double s = corner.St[0] - std::floor(corner.St[0]), t = corner.St[1] - std::floor(corner.St[1]);
            double in = 0.0;   // texels from the nearest edge
            for (const auto &r : How.Where) in = std::max(in, std::min({(s - r[0]) * Drawn.Width, (r[1] - s) * Drawn.Width, (t - r[2]) * Drawn.Height, (r[3] - t) * Drawn.Height}));
            const double part = std::clamp((in - 1.0) / 14.0, 0.0, 1.0), light = 1.0 - 0.45 * part * part * (3.0 - 2.0 * part);
            for (size_t k = 0; k < 4U; ++k) {
                const double colour = static_cast<double>(a) * face[0].Colour[k] + static_cast<double>(b) * face[1].Colour[k] + static_cast<double>(c) * face[2].Colour[k];
                corner.Colour[k] = static_cast<uint8_t>(std::lround(std::clamp(colour * (k < 3U ? light : 1.0), 0.0, 255.0)));
            }
            return corner;
        };
        for (int i = 0; i < kParts; ++i)
            for (int j = 0; i + j < kParts; ++j) {
                for (const Corner &corner : {at(i, j), at(i + 1, j), at(i, j + 1)}) to.push_back(corner);
                if (i + j + 1 < kParts)
                    for (const Corner &corner : {at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)}) to.push_back(corner);
            }
    }

    // Which way each corner of a card faces; for one on a wall, away from the wall
    void Face(size_t card) {
        const Sheet &sheet = Cards[card];
        std::map<std::array<int, 3>, V3> sum;
        const auto key = [](const V3 &p) {
            return std::array<int, 3>{static_cast<int>(std::lround(p[0] * 4.0)), static_cast<int>(std::lround(p[1] * 4.0)), static_cast<int>(std::lround(p[2] * 4.0))};
        };
        double space = 0.0, picture = 0.0, out = 0.0;
        for (const Sheet::Face &face : sheet.Faces) {
            const V3 n = Cross(Add(face.P[1], face.P[0], -1.0), Add(face.P[2], face.P[0], -1.0));
            space += Length(n);
            picture += std::abs((face.St[1][0] - face.St[0][0]) * (face.St[2][1] - face.St[0][1]) - (face.St[2][0] - face.St[0][0]) * (face.St[1][1] - face.St[0][1]));
            for (const V3 &p : face.P) sum[key(p)] = Add(sum[key(p)], n);
            if (How.Climbs)
                if (const auto wall = Around.Near(Scale(Add(Add(face.P[0], face.P[1]), face.P[2]), 1.0 / 3.0), 60.0)) out += Dot(wall->Normal, n);
        }
        Units.push_back(std::sqrt(space / std::max(picture * Drawn.Width * Drawn.Height, 1.0e-9)));
        auto &facing = Facings.emplace_back();
        for (const Sheet::Face &face : sheet.Faces) {
            auto &corners = facing.emplace_back();
            for (size_t i = 0; i < 3U; ++i) corners[i] = Scale(Unit(sum[key(face.P[i])]), out < 0.0 ? -1.0 : 1.0);
        }
    }
    V3 Out(size_t card, double s, double t) const {
        const Sheet &sheet = Cards[card];
        std::array<double, 3> w{};
        const Sheet::Face &face = sheet.Nearest(s, t, w);
        const auto &corners = Facings[card][static_cast<size_t>(&face - sheet.Faces.data())];
        V3 n{};
        for (size_t i = 0; i < 3U; ++i) n = Add(n, corners[i], std::clamp(w[i], 0.0, 1.0));
        return Unit(n);
    }
    double Off(const V3 &p) const {
        const double wave = std::sin(0.085 * p[0] + 0.05 * p[2] + Phase[0] + 1.7 * std::sin(0.06 * p[1] + Phase[1])) * std::cos(0.11 * p[1] + Phase[2] + 0.07 * (p[0] + p[2]));
        if (How.Front) return How.Sway * (0.7 + 0.3 * wave);
        return How.Climbs ? How.Sway * (0.42 + 0.30 * wave) : How.Sway * wave;
    }
    V3 On(size_t card, double s, double t, double extra = 0.0) const {
        const V3 p = Cards[card].Point(s, t, 0.0);
        return Add(p, Out(card, s, t), Off(p) + extra);
    }
    // Where a card lies, or the wall where that is in front of it
    V3 Under(size_t card, double s, double t) const {
        const V3 p = Cards[card].Point(s, t, 0.0), n = Out(card, s, t);
        const auto wall = Around.Near(p, 12.0);
        const double sunk = wall && Dot(wall->Normal, n) > 0.2 ? Dot(Add(wall->At, p, -1.0), n) : 0.0;
        return sunk > 0.0 ? Add(p, n, sunk) : p;
    }
    // A point of a stem that climbs: it lies against what is behind it and lifts off it now and then on its way. One
    // place, one height, whichever stem it is on.
    V3 Laid(size_t card, double s, double t, double radius, double extra = 0.0) const {
        if (!How.Climbs) return On(card, s, t, extra);
        const V3 p = Under(card, s, t);
        const double low = radius * 0.55, high = std::max(4.8 - radius, low);
        const double rise = std::pow(std::abs(std::sin(p[1] * std::numbers::pi / 45.0 + 0.05 * (p[0] + p[2]) + Phase[3])), 0.7);
        return Add(p, Out(card, s, t), low + (std::clamp(Off(p) + extra, std::min(radius, high), high) - low) * rise);
    }

    // The leaves of one card as they are painted, wherever its picture is repeated: in front of the wall behind it, or
    // on both sides of a card that hangs free
    void Paint(size_t card) {
        if (How.Painted.empty()) return;
        const Sheet &sheet = Cards[card];
        const double w = Drawn.Width, h = Drawn.Height;
        V2 low{1.0e9, 1.0e9}, high{-1.0e9, -1.0e9};
        for (const Sheet::Face &face : sheet.Faces)
            for (const V2 &st : face.St)
                for (size_t k = 0; k < 2U; ++k) low[k] = std::min(low[k], st[k]), high[k] = std::max(high[k], st[k]);
        const auto put = [&](const std::array<float, 5> &leaf, const V2 &by, double turn, double side, double lift, double dim) {
            const double x = (leaf[0] + leaf[2]) / 2.0, y = (leaf[1] + leaf[3]) / 2.0, c = std::cos(turn), s = std::sin(turn);
            const V2 along{(leaf[2] - leaf[0]) / 2.0, (leaf[3] - leaf[1]) / 2.0};
            const V2 half{along[0] * c - along[1] * s, along[0] * s + along[1] * c};
            const double wide = leaf[4] / 2.0 / std::max(std::hypot(half[0], half[1]), 1.0e-6);
            const V2 middle{x / w + by[0], y / h + by[1]};
            if (!sheet.Covers(middle[0], middle[1])) return;
            if (!How.Strands.empty() && !sheet.Covers(middle[0] - half[0] / w, middle[1] - half[1] / h)) return;   // (none starts off its wall)
            const auto at = [&](double u, double v) { return sheet.Point(middle[0] + (half[0] * u - half[1] * wide * v) / w, middle[1] + (half[1] * u + half[0] * wide * v) / h, 0.0); };
            Leaf bud;
            bud.N = Scale(Out(card, middle[0], middle[1]), side), bud.Colour = Scale(sheet.Colour(middle[0], middle[1]), dim);
            bud.Way = Scale(Add(at(1.0, 0.0), at(-1.0, 0.0), -1.0), 1.07), bud.Side = Scale(Add(at(0.0, 1.0), at(0.0, -1.0), -1.0), 1.10);
            bud.Size = Length(bud.Way), bud.Card = card, bud.Paint = &leaf;
            if (bud.Size < 0.5 || Length(bud.Side) < 0.25) return;
            const V3 on = at(-1.0, 0.0);
            bud.P = Add(on, bud.N, side * Off(on) + lift * bud.Size);
            if (const auto wall = Around.Near(bud.P, 12.0); wall && Dot(wall->Normal, bud.N) > 0.2)
                bud.P = Add(bud.P, bud.N, std::max(0.8 - Dot(Add(bud.P, wall->At, -1.0), bud.N), 0.0));
            Buds.push_back(bud);
        };
        for (int j = static_cast<int>(std::floor(low[1])); j <= static_cast<int>(std::floor(high[1])); ++j)
            for (int i = static_cast<int>(std::floor(low[0])); i <= static_cast<int>(std::floor(high[0])); ++i)
                for (const auto &leaf : How.Painted) {
                    const V2 middle{(leaf[0] + leaf[2]) / 2.0 / w + i, (leaf[1] + leaf[3]) / 2.0 / h + j};
                    if (!sheet.Covers(middle[0], middle[1])) continue;
                    const V3 p = sheet.Point(middle[0], middle[1], 0.0), n = Out(card, middle[0], middle[1]);
                    const auto wall = Around.Near(p, 30.0);
                    const bool held = How.Front || (wall && std::abs(Dot(wall->Normal, n)) > 0.5);
                    const double side = !How.Front && held && Dot(wall->Normal, n) < 0.0 ? -1.0 : 1.0;
                    put(leaf, {static_cast<double>(i), static_cast<double>(j)}, Lots.Normal(0.05), side, Lots.In(0.08, 0.20), 1.0);
                    const V2 by{i + Lots.Normal(2.0) / w, j + Lots.Normal(2.0) / h};
                    if (!held) put(leaf, by, Lots.Normal(0.15), -side, Lots.In(0.08, 0.20), 1.0);
                    else if (Lots.Next() < How.Extra) put(leaf, {by[0] + Lots.Normal(3.0) / w, by[1] + Lots.Normal(3.0) / h}, Lots.Normal(0.4), side, 0.01, 0.68);
                }
    }

    // The strands and leaves of one card's cut-out
    void Read(size_t card) {
        const Sheet &sheet = Cards[card];
        const Outline outline = Trace(sheet, Drawn, 460);
        const double dots = outline.Times;
        std::vector<uint8_t> green(outline.Solid.size(), 0U);
        for (size_t i = 0; i < green.size(); ++i) green[i] = outline.Solid[i] != 0U && outline.Green[i] > How.Green * std::max(outline.Red[i], 1.0F) ? 1U : 0U;
        struct Spot {
            double X, Y, R, By = 1.0;
        };
        std::vector<Spot> leaves;
        const bool leafy = HasSheet(How) && How.Painted.empty();
        if (leafy) {
            std::vector<float> depth = DepthOf(green, outline.Width, outline.Height, outline.Times);
            std::vector<uint32_t> order;
            for (size_t i = 0; i < depth.size(); ++i)
                if (depth[i] >= How.Smallest) order.push_back(static_cast<uint32_t>(i));
            std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return depth[a] != depth[b] ? depth[a] > depth[b] : a < b; });
            for (const uint32_t i : order) {
                const double r = depth[i];
                if (r <= 0.0) continue;   // too near another
                const int x = static_cast<int>(i % static_cast<uint32_t>(outline.Width)), y = static_cast<int>(i / static_cast<uint32_t>(outline.Width));
                leaves.push_back({x + 0.5, y + 0.5, r});
                const int reach = static_cast<int>(std::max(How.Apart, r * 1.5) * dots);
                for (int b = -reach; b <= reach; ++b)
                    for (int a = -reach; a <= reach; ++a)
                        if (a * a + b * b <= reach * reach && outline.Has(x + a, y + b)) depth[outline.Index(x + a, y + b)] = 0.0F;
            }
        }
        // A texture pack may paint it fuller here and leave it out there
        const bool shaped = leafy && How.Fills > 0.0 && Pack.Valid();
        const auto painted = [&](const V2 &p, double reach) {
            for (const double b : {-reach, 0.0, reach})
                for (const double a : {-reach, 0.0, reach}) {
                    const V2 st = outline.St(p[0] + a * dots, p[1] + b * dots);
                    if (Pack.Texel(static_cast<int>(std::floor(st[0] * Pack.Width)), static_cast<int>(std::floor(st[1] * Pack.Height)))[3] > 127) return true;
                }
            return false;
        };
        if (shaped) {
            std::erase_if(leaves, [&](const Spot &leaf) { return !painted({leaf.X, leaf.Y}, 1.5); });
            const double step = How.Fills * dots, greener = How.PackGreen > 0.0 ? How.PackGreen : How.Green;
            const size_t own = leaves.size();
            for (double y = 0.5 * step; y < outline.Height; y += step)
                for (double x = 0.5 * step; x < outline.Width; x += step) {
                    const V2 p{x + Lots.In(-0.4, 0.4) * step, y + Lots.In(-0.4, 0.4) * step};
                    if (p[0] < 0.0 || p[1] < 0.0 || p[0] >= outline.Width || p[1] >= outline.Height) continue;
                    const V2 st = outline.St(p[0], p[1]);
                    if (!sheet.Covers(st[0], st[1])) continue;
                    const uint8_t *texel = Pack.Texel(static_cast<int>(std::floor(st[0] * Pack.Width)), static_cast<int>(std::floor(st[1] * Pack.Height)));
                    if (texel[3] < 128 || ToRed(texel) <= greener) continue;
                    if (std::any_of(leaves.begin(), leaves.begin() + static_cast<ptrdiff_t>(own), [&](const Spot &leaf) { return std::hypot(p[0] - leaf.X, p[1] - leaf.Y) < 0.6 * step; })) continue;
                    leaves.push_back({p[0], p[1], 0.0, Lots.In(0.62, 0.95)});
                }
        }
        const Net net = NetOf(outline);
        std::vector<int> meeting = net.Meeting();
        const std::vector<bool> without = shaped ? Unpainted(net, [&](const V2 &p) { return painted(p, 2.0); }) : std::vector<bool>(net.Lines.size(), false);
        for (size_t i = 0; i < net.Lines.size(); ++i)
            if (without[i]) --meeting[net.Lines[i].A], --meeting[net.Lines[i].B];
        const auto clear = [&](const V2 &p) {
            return std::all_of(leaves.begin(), leaves.end(), [&](const Spot &leaf) { return std::hypot(p[0] - leaf.X, p[1] - leaf.Y) > How.Apart * 0.7 * dots; });
        };
        const size_t base = Places.size();
        for (const V2 &p : net.Places) {
            const V2 st = outline.St(p[0], p[1]);
            Places.push_back({On(card, st[0], st[1]), sheet.Colour(st[0], st[1]), card, 0.0});
        }
        struct Made {
            size_t A, B;
            std::vector<V2> St;
            std::vector<double> R;
        };
        std::vector<Made> made;
        for (size_t number = 0; number < net.Lines.size(); ++number) {
            if (without[number]) continue;
            const Net::Line &line = net.Lines[number];
            const double length = static_cast<double>(line.Dots.size());
            if (How.Links > 0.0 && length < How.Links * dots && meeting[line.A] > 2 && meeting[line.B] > 2) {   // a leaf that touches the next strand
                double leaf = 0.0;
                for (const V2 &p : line.Dots) leaf += green[outline.Index(std::min(static_cast<int>(p[0]), outline.Width - 1), std::min(static_cast<int>(p[1]), outline.Height - 1))];
                const V2 &a = line.Dots.front(), &b = line.Dots.back(), &middle = line.Dots[line.Dots.size() / 2U];
                if (leaf / length > 0.28 && std::abs(a[0] - b[0]) > 1.5 * std::abs(a[1] - b[1])) {
                    if (leafy && clear(middle)) leaves.push_back({middle[0], middle[1], How.Smallest * 1.3});
                    --meeting[line.A], --meeting[line.B];
                    continue;
                }
            }
            if (length < How.Shoot * dots && (meeting[line.A] == 1) != (meeting[line.B] == 1)) {   // a shoot shorter than a leaf is one
                const V2 &tip = net.Places[meeting[line.A] == 1 ? line.A : line.B];
                if (leafy && clear(tip)) leaves.push_back({tip[0], tip[1], How.Smallest * 1.1});
                continue;
            }
            std::vector<V2> smooth = line.Dots;
            for (int pass = 0; pass < static_cast<int>(outline.Times * How.Ease); ++pass) {
                std::vector<V2> next = smooth;
                for (size_t i = 1U; i + 1U < smooth.size(); ++i)
                    for (size_t k = 0; k < 2U; ++k) next[i][k] = (smooth[i - 1U][k] + 2.0 * smooth[i][k] + smooth[i + 1U][k]) / 4.0;
                smooth.swap(next);
            }
            const int count = std::max(2, static_cast<int>(std::lround(length / (How.Step * dots))) + 1);
            Made one{line.A, line.B, {}, {}};
            for (int i = 0; i < count; ++i) {
                const double at = static_cast<double>(i) * (length - 1.0) / (count - 1);
                const size_t k = std::min(static_cast<size_t>(at), line.Dots.size() - 2U);
                const double part = at - static_cast<double>(k);
                const V2 p{smooth[k][0] + (smooth[k + 1U][0] - smooth[k][0]) * part, smooth[k][1] + (smooth[k + 1U][1] - smooth[k][1]) * part};
                one.St.push_back(outline.St(p[0], p[1]));
                one.R.push_back(outline.Depth[outline.Index(std::clamp(static_cast<int>(p[0]), 0, outline.Width - 1), std::clamp(static_cast<int>(p[1]), 0, outline.Height - 1))]);
            }
            std::vector<double> sorted = one.R;
            std::sort(sorted.begin(), sorted.end());
            const double most = sorted[(sorted.size() - 1U) * 35U / 100U] * 1.3;
            const double wider = How.Strands.empty() ? 0.0 : kDrawnWider;
            for (double &r : one.R) r = std::clamp((std::min(r, most) - wider) * Units[card] * How.Stem, How.Least, How.Most);
            for (const auto &[place, r] : {std::pair{one.A, one.R.front()}, std::pair{one.B, one.R.back()}}) Places[base + place].Radius = std::max(Places[base + place].Radius, r);
            made.push_back(std::move(one));
        }
        for (size_t i = base; i < Places.size(); ++i)
            if (Places[i].Radius > 0.0) {
                const V2 st = outline.St(net.Places[i - base][0], net.Places[i - base][1]);
                Places[i].P = Laid(card, st[0], st[1], Places[i].Radius);
            }
        for (const Made &one : made) {
            Stem stem{base + one.A, base + one.B, card, {}, {}, one.R};
            const double bow = Lots.In(-0.45, 0.45) * (How.Climbs ? How.Sway * 0.3 : How.Sway);
            for (size_t i = 0; i < one.St.size(); ++i) {
                const double part = static_cast<double>(i) / static_cast<double>(one.St.size() - 1U);
                const auto &st = one.St[i];
                stem.P.push_back(Laid(card, st[0], st[1], one.R[i], bow * std::sin(std::numbers::pi * part)));
                stem.Colour.push_back(sheet.Colour(st[0], st[1]));
            }
            stem.P.front() = Places[stem.A].P, stem.P.back() = Places[stem.B].P;
            Stems.push_back(std::move(stem));
        }
        Paint(card);
        for (const Spot &leaf : leaves)
            for (int second = 0; second < 1 + (Lots.Next() < How.Extra ? 1 : 0); ++second) {
                const double deep = leaf.By < 1.0 ? Lots.In(0.5, 1.05) : 1.0;   // (among many some lie deeper, in the shade)
                V2 st = outline.St(leaf.X, leaf.Y);
                if (second != 0) {
                    st = {st[0] + Lots.Normal(2.2) / Drawn.Width, st[1] + Lots.Normal(2.2) / Drawn.Height};
                    if (!sheet.Covers(st[0], st[1])) continue;
                }
                Buds.push_back({On(card, st[0], st[1]), Scale(sheet.Colour(st[0], st[1]), deep), Out(card, st[0], st[1]), Under(card, st[0], st[1]),
                                std::clamp(leaf.R, 1.25, How.Largest) * leaf.By * 2.0 * How.LeafSize * Units[card] * Lots.In(0.85, 1.18) * (second != 0 ? 0.8 : 1.0), card});
            }
    }

    // The strands of a net that the texture pack leaves out, but for those that others hang by
    template <class Painted> static std::vector<bool> Unpainted(const Net &net, Painted &&painted) {
        std::vector<std::pair<double, size_t>> bare;
        for (size_t i = 0; i < net.Lines.size(); ++i) {
            const auto &dots = net.Lines[i].Dots;
            const auto there = std::count_if(dots.begin(), dots.end(), painted);
            if (const double part = static_cast<double>(there) / static_cast<double>(std::max<size_t>(dots.size(), 1U)); part < 0.45) bare.push_back({part, i});
        }
        std::sort(bare.begin(), bare.end());
        std::vector<bool> without(net.Lines.size(), false);
        std::vector<int> meeting = net.Meeting();
        for (bool again = true; again;) {
            again = false;
            for (const auto &[part, i] : bare) {
                if (without[i]) continue;
                const auto a = static_cast<size_t>(net.Lines[i].A), b = static_cast<size_t>(net.Lines[i].B);
                bool spare = meeting[a] == 1 || meeting[b] == 1;
                if (!spare) {   // is there another way from one end to the other?
                    std::vector<bool> seen(net.Places.size(), false);
                    std::vector<size_t> next{a};
                    seen[a] = true;
                    while (!next.empty() && !seen[b]) {
                        const size_t at = next.back();
                        next.pop_back();
                        for (size_t k = 0; k < net.Lines.size(); ++k) {
                            if (without[k] || k == i) continue;
                            const auto from = static_cast<size_t>(net.Lines[k].A), to = static_cast<size_t>(net.Lines[k].B);
                            if (from == at && !seen[to]) seen[to] = true, next.push_back(to);
                            if (to == at && !seen[from]) seen[from] = true, next.push_back(from);
                        }
                    }
                    spare = a == b || seen[b];
                }
                if (spare) without[i] = true, --meeting[a], --meeting[b], again = true;
            }
        }
        return without;
    }

    // What stands in the ground there: each plant of the picture that the card shows
    void Stand(size_t card) {
        const Sheet &sheet = Cards[card];
        const double w = Drawn.Width, h = Drawn.Height;
        V2 low{1.0e9, 1.0e9}, high{-1.0e9, -1.0e9};
        for (const Sheet::Face &face : sheet.Faces)
            for (const V2 &st : face.St)
                for (size_t k = 0; k < 2U; ++k) low[k] = std::min(low[k], st[k]), high[k] = std::max(high[k], st[k]);
        // About as light as it is painted there, for its leaves' own paint
        const auto tone = [&](double x, double y, int kind) {
            double sum = 0.0, count = 0.0;
            for (int b = -3; b <= 3; ++b)
                for (int a = -3; a <= 3; ++a)
                    if (const uint8_t *texel = Drawn.Texel(static_cast<int>(x) + a, static_cast<int>(y) + b); texel[3] > 200)
                        count += 1.0, sum += texel[0] + texel[1] + texel[2];
            return count > 0.0 ? std::clamp(0.5 + 0.55 * sum / count / Own.Lit[static_cast<size_t>(kind)], 0.62, 1.15) : 1.0;
        };
        const auto tinted = [&](double s, double t, double by) { return Scale(sheet.Colour(s, t), by); };
        for (int j = static_cast<int>(std::floor(low[1])); j <= static_cast<int>(std::floor(high[1])); ++j)
            for (int i = static_cast<int>(std::floor(low[0])); i <= static_cast<int>(std::floor(high[0])); ++i)
                for (const Standing &plant : How.Stands) {
                    const auto &middle = plant.Stem[plant.Stem.size() / 2U];
                    if (!sheet.Covers(middle[0] / w + i, middle[1] / h + j)) continue;
                    const auto at = [&](double x, double y) { return sheet.Point(x / w + i, y / h + j, 0.0); };
                    Path path;
                    path.Card = card, path.Kind = plant.Kind;
                    const auto put = [&](const V3 &p, const std::array<float, 3> &from) {
                        path.P.push_back(p), path.R.push_back(std::max(from[2] * Units[card], How.Least * 0.6));
                        path.Colour.push_back(tinted(from[0] / w + i, from[1] / h + j, tone(from[0], from[1], plant.Kind)));
                    };
                    const V3 foot = at(plant.Stem[0][0], plant.Stem[0][1]), up = Unit(Add(at(plant.Stem[1][0], plant.Stem[1][1]), foot, -1.0));
                    const auto ground = Around.Near(foot, 16.0);
                    V3 root = Add(foot, up, -1.5);
                    if (ground) {   // a little under it, and in from its edge
                        const V3 way = Add(ground->At, foot, -1.0);
                        root = Add(Add(ground->At, ground->Normal, -0.8), Length(way) > 0.05 ? Unit(way) : Scale(up, -1.0), 1.2);
                    }
                    put(root, plant.Stem[0]);
                    for (const auto &point : plant.Stem) put(at(point[0], point[1]), point);
                    Paths.push_back(std::move(path));
                    double hand = Lots.Next() < 0.5 ? 1.0 : -1.0;
                    for (const auto &leaf : plant.Leaves) {
                        const double x = (leaf[0] + leaf[2]) / 2.0, y = (leaf[1] + leaf[3]) / 2.0;
                        const V3 from = at(leaf[0], leaf[1]), along = Add(at(leaf[2], leaf[3]), from, -1.0), side = Cross(Out(card, x / w + i, y / h + j), along);
                        if (Length(along) < 0.4 || Length(side) < 1.0e-6) continue;
                        hand = -hand;
                        Leaf bud;
                        bud.P = from, bud.Card = card, bud.Kind = plant.Kind, bud.Paint = &leaf, bud.Way = along, bud.Size = Length(along);
                        bud.N = Scale(Out(card, x / w + i, y / h + j), hand), bud.Side = Scale(Unit(side), leaf[4] * Units[card]);
                        bud.Colour = tinted(x / w + i, y / h + j, tone(x, y, plant.Kind));
                        Buds.push_back(bud);
                    }
                }
    }

    // Every network of stems is held by the room, or by one that is
    std::vector<size_t> Parent;
    size_t Root(size_t i) {
        while (Parent[i] != i) i = Parent[i] = Parent[Parent[i]];
        return i;
    }
    size_t Wall() const { return Places.size(); }
    Ends AtPlaces() const {
        Ends at(Places.size());
        for (size_t i = 0; i < Stems.size(); ++i) at[Stems[i].A].push_back({i, false}), at[Stems[i].B].push_back({i, true});
        return at;
    }
    V3 Outward(const std::pair<size_t, bool> &end) const {   // the way a stem runs on past its end
        const Stem &stem = Stems[end.first];
        return end.second ? Add(stem.P.back(), stem.P[stem.P.size() - 2U], -1.0) : Add(stem.P.front(), stem.P[1], -1.0);
    }
    void Fix(size_t place, const Room::Touch &touch, const Ends &at) {
        const V3 &p = Places[place].P;
        if (How.InSolid && touch.Far > 0.05 && Dot(Add(p, touch.At, -1.0), touch.Normal) < 0.0) {
            Held[place] = {Add(p, V3{0.0, 0.5, 0.0})};
            Parent[Root(place)] = Root(Wall());
            return;
        }
        const V3 n = touch.Far < 1.0e-3 || Dot(Add(p, touch.At, -1.0), touch.Normal) > 0.0 ? touch.Normal : Scale(touch.Normal, -1.0);
        const V3 in = Add(touch.At, n, -(0.6 + std::max(Places[place].Radius, 0.3)));
        std::vector<V3> path{in};
        if (touch.Far > 0.05) {
            std::vector<V3> stem = Bend(p, touch.At, touch.Far > 2.0 ? Outward(at[place].front()) : V3{});
            std::reverse(stem.begin(), stem.end());
            path.insert(path.end(), stem.begin(), stem.end() - 1);
        }
        Held[place] = std::move(path);
        Parent[Root(place)] = Root(Wall());
    }
    void Hold() {
        Parent.resize(Places.size() + 1U);
        for (size_t i = 0; i < Parent.size(); ++i) Parent[i] = i;
        for (const Stem &stem : Stems) Parent[Root(stem.A)] = Root(stem.B);
        const Ends at = AtPlaces();
        std::vector<size_t> toStem;
        for (size_t place = 0; place < Places.size(); ++place) {
            if (at[place].size() != 1U) continue;
            const Stem &stem = Stems[at[place].front().first];
            const bool distant = at[place].front().second;
            if (!How.Climbs) {   // an end that points down is a tip: free to hang
                double length = 0.0;
                size_t j = 0U;
                const auto point = [&](size_t i) -> const V3 & { return stem.P[distant ? stem.P.size() - 1U - i : i]; };
                while (j + 1U < stem.P.size() && length < 8.0) length += Between(point(j), point(j + 1U)), ++j;
                if (point(0U)[1] - point(j)[1] <= 0.25 * std::max(length, 1.0e-3)) continue;
            }
            if (const auto touch = Around.Near(Places[place].P, How.Reach, true)) Fix(place, *touch, at);
            else if (!How.Climbs && !How.FreeEnds) toStem.push_back(place);
        }
        if (!How.Climbs) {   // one with no clear upper end hangs from its highest place
            std::map<size_t, size_t> top;
            for (size_t place = 0; place < Places.size(); ++place) {
                const size_t root = Root(place);
                if (at[place].empty() || root == Root(Wall())) continue;
                const auto [found, fresh] = top.emplace(root, place);
                if (!fresh && Places[place].P[1] > Places[found->second].P[1]) found->second = place;
            }
            for (const auto &[root, place] : top) {
                auto touch = Around.Near(Places[place].P, How.Front ? 15.0 : 45.0, true);
                if (!touch) touch = Around.Near(Places[place].P, How.Front ? 15.0 : 45.0);
                if (!touch) continue;
                double beside = 1.0e9;
                for (const Stem &stem : Stems)
                    if (Root(stem.A) != root)
                        for (const V3 &p : stem.P) beside = std::min(beside, Between(p, Places[place].P));
                if (beside >= How.Beside * touch->Far) Fix(place, *touch, at);
            }
        }
        for (const size_t place : toStem) {   // an upper end with no surface over it joins the nearest strand
            const V3 &p = Places[place].P;
            const auto touch = Around.Near(p, How.Front ? 15.0 : 200.0);
            const Stem *best = nullptr;
            size_t point = 0U;
            double least = 1.0e9;
            for (size_t i = 0; i < Stems.size(); ++i) {
                if (i == at[place].front().first) continue;
                for (size_t j = 0; j < Stems[i].P.size(); ++j) {
                    const double distant = Between(Stems[i].P[j], p) + 3.0 * std::max(0.0, p[1] - Stems[i].P[j][1]);
                    if (distant < least) least = distant, best = &Stems[i], point = j;
                }
            }
            if (best != nullptr && (!touch || touch->Far > 45.0)) {
                if (Between(best->P[point], p) > std::min(90.0, How.Carry)) continue;   // (too far off for one plant: it stays as it is painted)
                Joins.push_back({place, best->P[point], best->R[point]});
                Parent[Root(place)] = Root(best->A);
            } else if (touch && touch->Far <= How.Carry) Fix(place, *touch, at);
        }
        // What is loose still is joined to the nearest strand that is held, upwards for choice, or to the nearest surface
        struct Way {
            double Far = 1.0e9;
            size_t Place = 0U;
            const Stem *To = nullptr;
            size_t Point = 0U;
            Room::Touch Touch;
        };
        std::map<size_t, Way> loose;
        std::map<size_t, std::vector<size_t>> members;
        const auto tell = [&](const std::vector<size_t> &held) {   // of strands held only now
            for (auto &[root, way] : loose)
                for (const size_t place : members[root]) {
                    const V3 &p = Places[place].P;
                    for (const size_t i : held)
                        for (size_t j = 0; j < Stems[i].P.size(); ++j) {
                            const V3 &q = Stems[i].P[j];
                            const double dy = p[1] - q[1];
                            if (std::abs(dy) >= way.Far) continue;
                            const double distant = Between(p, q) + 1.5 * std::max(0.0, dy);
                            if (distant < way.Far) way = {distant, place, &Stems[i], j, {}};
                        }
                }
        };
        std::map<size_t, std::vector<size_t>> strands;
        std::vector<size_t> held;
        for (size_t i = 0; i < Stems.size(); ++i) {
            const size_t root = Root(Stems[i].A);
            if (root == Root(Wall())) held.push_back(i);
            else strands[root].push_back(i);
        }
        for (size_t place = 0; place < Places.size(); ++place) {
            const size_t root = Root(place);
            if (at[place].empty() || root == Root(Wall())) continue;
            members[root].push_back(place);
            Way &way = loose[root];
            if (const auto touch = Around.Near(Places[place].P, How.Front ? 15.0 : 220.0); touch && touch->Far + 2.0 < way.Far) way = {touch->Far + 2.0, place, nullptr, 0U, *touch};
        }
        tell(held);
        while (!loose.empty()) {
            auto next = std::min_element(loose.begin(), loose.end(), [](const auto &a, const auto &b) { return a.second.Far < b.second.Far; });
            const bool alone = How.Front && next->second.Far > 14.0;   // the largest left hangs by itself, the others by it
            if (alone) next = std::max_element(loose.begin(), loose.end(), [&](const auto &a, const auto &b) { return strands[a.first].size() < strands[b.first].size(); });
            const size_t root = next->first;
            const Way way = next->second;
            loose.erase(next);
            if (alone) {
                size_t top = members[root].front();
                for (const size_t place : members[root])
                    if (Places[place].P[1] > Places[top].P[1]) top = place;
                Held[top] = {Add(Places[top].P, V3{0.0, 0.5, 0.0})};
                Parent[Root(top)] = Root(Wall());
                tell(strands[root]);
                continue;
            }
            if (way.Far > How.Carry) break;   // nothing solid anywhere near
            if (way.To == nullptr) Fix(way.Place, way.Touch, at);
            else {
                Joins.push_back({way.Place, way.To->P[way.Point], way.To->R[way.Point]});
                Parent[Root(way.Place)] = Root(Wall());
            }
            tell(strands[root]);
        }
        // Nothing solid is known anywhere near them: they stay as they are painted, each network from its highest place
        for (size_t i = 0; i < Stems.size(); ++i) {
            const size_t root = Root(Stems[i].A);
            if (root == Root(Wall())) continue;
            size_t top = Stems[i].A;
            for (size_t place = 0; place < Places.size(); ++place)
                if (!at[place].empty() && Root(place) == root && Places[place].P[1] > Places[top].P[1]) top = place;
            Held[top] = {Add(Places[top].P, V3{0.0, 0.5, 0.0})};
            Parent[root] = Root(Wall());
        }
    }

    // Long strands: from where one is held straight on through every fork to its tip
    void Lead() {
        const Ends at = AtPlaces();
        std::vector<bool> done(Stems.size(), false);
        for (size_t i = 0; i < Stems.size(); ++i) done[i] = Root(Stems[i].A) != Root(Wall());
        const auto radius = [&](size_t place) {
            const auto &[stem, distant] = at[place].front();
            return distant ? Stems[stem].R.back() : Stems[stem].R.front();
        };
        const auto walk = [&](size_t place, Path path) {
            const size_t head = path.P.size();
            bool any = false;
            for (;;) {
                const V3 way = path.P.size() > 1U ? Unit(Add(path.P.back(), path.P[path.P.size() - 2U], -1.0)) : V3{0.0, -1.0, 0.0};
                const std::pair<size_t, bool> *best = nullptr;
                double most = -1.0e9;
                for (const auto &end : at[place]) {
                    if (done[end.first]) continue;
                    const Stem &stem = Stems[end.first];
                    const size_t k = std::min<size_t>(2U, stem.P.size() - 1U);
                    const V3 on = end.second ? Add(stem.P[stem.P.size() - 1U - k], stem.P.back(), -1.0) : Add(stem.P[k], stem.P.front(), -1.0);
                    const double score = Dot(Unit(on), way) + 0.012 * static_cast<double>(stem.P.size());
                    if (score > most) most = score, best = &end;
                }
                if (best == nullptr) break;
                const Stem &stem = Stems[best->first];
                done[best->first] = true;
                if (!any) path.Card = stem.Card;
                any = true;
                const size_t count = stem.P.size();
                for (size_t i = path.P.empty() ? 0U : 1U; i < count; ++i) {
                    const size_t j = best->second ? count - 1U - i : i;
                    path.P.push_back(stem.P[j]), path.R.push_back(stem.R[j]), path.Colour.push_back(stem.Colour[j]);
                }
                const size_t to = best->second ? stem.A : stem.B;
                if (to == place) break;
                place = to;
            }
            if (path.P.size() < 2U || (!any && head < 2U)) return;
            path.Free = any && at[place].size() == 1U && Held.find(place) == Held.end() &&
                        std::none_of(Joins.begin(), Joins.end(), [&](const Join &join) { return join.From == place; });
            Paths.push_back(std::move(path));
        };
        for (const auto &[place, head] : Held) {
            Path path;
            path.Card = Places[place].Card;
            for (size_t i = 0; i < head.size(); ++i) path.P.push_back(head[i]), path.R.push_back(radius(place) * (i == 0U ? 1.35 : 1.1)), path.Colour.push_back(Places[place].Colour);
            path.P.push_back(Places[place].P), path.R.push_back(radius(place)), path.Colour.push_back(Places[place].Colour);
            walk(place, std::move(path));
        }
        for (const Join &join : Joins) {
            std::vector<V3> stem = Bend(Places[join.From].P, join.To, at[join.From].size() == 1U ? Outward(at[join.From].front()) : V3{}, 0.05);
            std::reverse(stem.begin(), stem.end());
            Path path;
            path.Card = Places[join.From].Card;
            for (size_t i = 0; i < stem.size(); ++i) {
                const double part = static_cast<double>(i) / static_cast<double>(stem.size() - 1U), own = radius(join.From), from = std::min(own, join.Radius);
                path.R.push_back(from + (own - from) * part), path.Colour.push_back(Places[join.From].Colour);
                path.P.push_back(stem[i]);
            }
            walk(join.From, std::move(path));
        }
        for (bool more = true; more;) {   // side branches, from a strand that is there already
            more = false;
            size_t start = ~size_t{0};
            for (size_t i = 0; i < Stems.size() && start == ~size_t{0}; ++i) {
                if (done[i]) continue;
                more = true;
                for (const size_t place : {Stems[i].A, Stems[i].B})
                    if (std::any_of(at[place].begin(), at[place].end(), [&](const auto &end) { return done[end.first]; })) start = place;
            }
            if (!more) break;
            if (start == ~size_t{0}) {   // (a network held at a place with no strand led from it yet)
                for (size_t i = 0; i < Stems.size(); ++i)
                    if (!done[i]) {
                        start = Stems[i].A;
                        break;
                    }
            }
            Path path;
            path.P.push_back(Places[start].P), path.R.push_back(radius(start)), path.Colour.push_back(Places[start].Colour);
            walk(start, std::move(path));
        }
        for (Path &path : Paths) {
            Path kept;
            for (size_t i = 0; i < path.P.size(); ++i)
                if (kept.P.empty() || Between(path.P[i], kept.P.back()) > 1.0e-3) kept.P.push_back(path.P[i]), kept.R.push_back(path.R[i]), kept.Colour.push_back(path.Colour[i]);
            path.P.swap(kept.P), path.R.swap(kept.R), path.Colour.swap(kept.Colour);
            if (path.Free)
                for (size_t i = 0, count = std::min<size_t>(4U, path.R.size()); i < count; ++i)
                    path.R[path.R.size() - count + i] *= count > 1U ? 1.0 - 0.4 * static_cast<double>(i) / static_cast<double>(count - 1U) : 1.0;
        }
        std::erase_if(Paths, [](const Path &path) { return path.P.size() < 2U; });
    }

    static double Shade(const V3 &n) {   // of what faces up, down and along
        return 1.0 + 0.18 * std::max(n[1], 0.0) - 0.45 * std::max(-n[1], 0.0) - 0.09 * std::max(0.0, 1.0 - std::abs(n[1]));
    }
    Corner Make(size_t card, const V3 &p, const V2 &st, const V3 &colour, double light) const {
        const Sheet &sheet = Cards[card];
        Corner corner{};
        for (size_t k = 0; k < 3U; ++k) {
            corner.Position[k] = static_cast<float>(p[k]);
            corner.Colour[k] = static_cast<uint8_t>(std::lround(std::clamp(colour[k] * light, 0.0, 1.0) * 255.0));
        }
        std::copy(sheet.Normal, sheet.Normal + 3, corner.Normal);
        corner.Colour[3] = static_cast<uint8_t>(sheet.Faces.front().Alpha);
        corner.St[0] = static_cast<float>(st[0]), corner.St[1] = static_cast<float>(st[1]);
        return corner;
    }
    // One stem from its first point to its last, closed at both ends
    void Tube(Group &to, const Path &path, int most) const {
        const size_t count = path.P.size();
        const double widest = *std::max_element(path.R.begin(), path.R.end());
        const int sides = widest > 0.55 ? most : std::max(3, most - 1);
        std::vector<std::vector<Corner>> rings(count);
        const double strip = WearsOf(How, path.Kind).From - WearsOf(How, 0).From;
        V3 side{};
        double run = 0.0;
        for (size_t i = 0; i < count; ++i) {
            const V3 along = Unit(Add(path.P[std::min(i + 1U, count - 1U)], path.P[i == 0U ? 0U : i - 1U], -1.0));
            if (i == 0U) side = Cross(along, Cards[path.Card].N);
            else side = Add(side, along, -Dot(side, along)), run += Between(path.P[i], path.P[i - 1U]);
            if (Length(side) < 0.15) side = Cross(along, std::abs(along[1]) < 0.9 ? V3{0.0, 1.0, 0.0} : V3{1.0, 0.0, 0.0});
            side = Unit(side);
            const V3 out = Cross(side, along);
            const double turn = std::abs(std::remainder(run / (Own.Long * Units[path.Card]), 2.0));   // to and fro along the strip
            for (int k = 0; k < sides; ++k) {
                const double angle = 2.0 * std::numbers::pi * (k + 0.5) / sides, a = 0.5 + 0.5 * std::cos(angle);
                const V3 way = Add(Scale(side, std::cos(angle)), out, std::sin(angle));
                V3 colour = path.Colour[i];
                for (size_t c = 0; c < 3U; ++c) colour[c] *= Own.Tint[c];
                rings[i].push_back(Make(path.Card, Add(path.P[i], way, path.R[i]),
                                        {Own.Strip[0] + strip + Own.Across[0] * a + Own.Along[0] * turn, Own.Strip[1] + Own.Across[1] * a + Own.Along[1] * turn}, colour, Shade(way)));
            }
        }
        to.FineParts.push_back(to.Fine.size());
        const auto face = [&](const Corner &a, const Corner &b, const Corner &c) { to.Fine.push_back(a), to.Fine.push_back(b), to.Fine.push_back(c); };
        const auto n = static_cast<size_t>(sides);
        for (size_t i = 0; i + 1U < count; ++i)
            for (size_t k = 0; k < n; ++k) {
                const Corner &a = rings[i][k], &b = rings[i][(k + 1U) % n], &c = rings[i + 1U][(k + 1U) % n], &d = rings[i + 1U][k];
                face(a, c, b), face(a, d, c);
            }
        for (size_t k = 1U; k + 1U < n; ++k) face(rings.front()[0], rings.front()[k], rings.front()[k + 1U]), face(rings.back()[0], rings.back()[k + 1U], rings.back()[k]);
    }

    // From inside a stem to inside the leaf that starts at base
    template <class Pressed> void Stalk(Group &to, const Leaf &bud, const V3 &on, const V3 &base, const V3 &way, Pressed &&pressed) const {
        Path stalk;
        stalk.Card = bud.Card, stalk.Kind = bud.Kind;
        std::vector<V3> path = Bend(on, base, {}, 0.06, 4);
        path.insert(path.begin(), Add(on, Unit(Add(path[1], on, -1.0)), -0.4));
        path.push_back(Add(base, way, 0.4));
        for (size_t i = 0; i < path.size(); ++i) {
            const double part = static_cast<double>(i) / static_cast<double>(path.size() - 1U);
            stalk.P.push_back(i < 2U ? path[i] : pressed(path[i])), stalk.Colour.push_back(bud.Colour);
            stalk.R.push_back(std::max(How.Least * 0.9, 0.24) * (1.0 - part) + std::max(How.Least * 0.6, 0.16) * part);
        }
        Tube(to, stalk, 3);
    }

    int AnyLeaf(int kind) {
        const Wears wears = WearsOf(How, kind);
        return wears.Leaf + static_cast<int>(Lots.Next() * wears.Leaves) % wears.Leaves;
    }

    // One leaf grown where it is painted: a pointed blade folded along its middle and curled
    void Blade(Group &to, const Leaf &bud, const V3 &on, double distant) {
        static constexpr std::array<V2, 7> kPlain{{{0.04, 0.0}, {0.0, 0.24}, {0.16, 0.43}, {0.36, 0.48}, {0.58, 0.38}, {0.80, 0.19}, {1.0, 0.0}}};
        static constexpr std::array<V2, 7> kLobed{{{0.04, 0.0}, {-0.07, 0.25}, {0.26, 0.54}, {0.38, 0.27}, {0.60, 0.25}, {0.80, 0.11}, {1.0, 0.0}}};
        const auto &kEdge = !How.Strands.empty() && How.Shape == LeafShape::Star ? kLobed : kPlain;
        static constexpr std::array<V2, 4> kMiddle{{{0.04, 0.0}, {0.34, 0.0}, {0.66, 0.0}, {1.0, 0.0}}};
        static constexpr std::array<std::array<int, 3>, 7> kFaces{{{0, 8, 9}, {0, 9, 1}, {1, 9, 10}, {1, 10, 11}, {1, 11, 2}, {2, 11, 12}, {2, 12, 3}}};   // from 7 on, of the edge
        const double size = bud.Size, wide = Length(bud.Side);
        const V3 way = Unit(Add(Unit(bud.Way), bud.N, Lots.In(0.12, 0.42)));
        const V3 aside = Unit(Add(Unit(bud.Side), bud.N, Lots.Normal(0.20)));
        const V3 y = Unit(Add(aside, way, -Dot(aside, way)));
        V3 z = Unit(Cross(way, y));
        if (Dot(z, bud.N) < 0.0) z = Scale(z, -1.0);
        const double root = kEdge[0][0] + std::max(0.45 / size, 0.08), fold = Lots.In(0.10, 0.24), curl = Lots.In(0.10, 0.22);
        V3 base = on;
        if (distant > 0.5) base = bud.P, Stalk(to, bud, on, base, way, [](const V3 &p) { return p; });
        const V3 from = Add(Add(base, way, -size * root), z, size * curl * root * root);
        const auto point = [&](double u, double v) { return Add(Add(Add(from, way, size * u), y, wide * v), z, wide * fold * std::abs(v) * 2.0 - size * curl * u * u); };
        const double light = Lots.In(0.94, 1.08);
        const int leaf = AnyLeaf(bud.Kind);
        to.FineParts.push_back(to.Fine.size());
        for (const double hand : {1.0, -1.0})
            for (const auto &face : kFaces) {
                Corner corners[3];
                V3 p[3];
                for (size_t c = 0; c < 3U; ++c) {
                    const V2 &q = face[c] < 7 ? kMiddle[static_cast<size_t>(face[c])] : kEdge[static_cast<size_t>(face[c] - 7)];
                    const double u = q[0], v = q[1] * hand;
                    p[c] = point(u, v);
                    // (the way its surface faces there, a little evened out over the fold)
                    const V3 slope = Unit(Add(Add(z, y, -2.0 * fold * hand), way, 2.0 * curl * u));
                    corners[c] = Make(bud.Card, p[c], OnLeaf(leaf, u, v), bud.Colour, light * Shade(Unit(Add(Scale(slope, 0.8), z, 0.2))));
                }
                if (Dot(Cross(Add(p[1], p[0], -1.0), Add(p[2], p[0], -1.0)), z) < 0.0) std::swap(corners[1], corners[2]);
                to.Fine.insert(to.Fine.end(), corners, corners + 3);
                if (TwoSided) continue;
                std::swap(corners[1], corners[2]);
                to.Fine.insert(to.Fine.end(), corners, corners + 3);
            }
    }

    // A leaf where each is painted: it starts inside its stem, or on a stalk that does
    // Where each leaf meets the stems
    struct Attached {
        V3 On{};
        double Distant = 1.0e9;
        size_t Of = 0U;
    };
    std::vector<Attached> Attach() const {
        struct Piece {
            V3 A, B;
            double Most;
            size_t Of;
        };
        std::vector<Piece> pieces;
        Boxes where(24.0);
        for (size_t of = 0; of < Paths.size(); ++of) {
            const Path &path = Paths[of];
            for (size_t i = 0; i + 1U < path.P.size(); ++i) {
                V3 low{}, high{};
                for (size_t k = 0; k < 3U; ++k) low[k] = std::min(path.P[i][k], path.P[i + 1U][k]), high[k] = std::max(path.P[i][k], path.P[i + 1U][k]);
                where.Put(static_cast<uint32_t>(pieces.size()), low, high);
                const bool tip = path.Free && i + 2U == path.P.size();
                pieces.push_back({path.P[i], path.P[i + 1U], tip ? std::max(0.3, 1.0 - 1.0 / std::max(Between(path.P[i], path.P[i + 1U]), 1.0e-6)) : 1.0, of});
            }
        }
        std::vector<Attached> all;
        all.reserve(Buds.size());
        for (const Leaf &bud : Buds) {
            V3 on{};
            size_t of = 0U;
            double distant = 1.0e9;
            for (const double reach : {6.0, 24.0, 90.0}) {
                where.Around(bud.P, reach, [&](uint32_t id) {
                    const Piece &piece = pieces[id];
                    const V3 d = Add(piece.B, piece.A, -1.0);
                    const V3 at = Add(piece.A, d, std::clamp(Dot(Add(bud.P, piece.A, -1.0), d) / std::max(Dot(d, d), 1.0e-9), 0.0, piece.Most));
                    if (const double here = Between(at, bud.P); here < distant) distant = here, on = at, of = piece.Of;
                });
                if (distant <= reach) break;
            }
            all.push_back({on, distant, of});
        }
        return all;
    }
    // Short stems that bear no leaf and meet no other: what shows of one between the leaves painted over it
    std::vector<bool> Scraps(const std::vector<Attached> &grown) const {
        std::vector<bool> bears(Paths.size(), false);
        for (const Attached &leaf : grown)
            if (leaf.Distant <= 90.0) bears[leaf.Of] = true;
        const auto cell = [](const V3 &p) { return std::array<long, 3>{std::lround(p[0] * 50.0), std::lround(p[1] * 50.0), std::lround(p[2] * 50.0)}; };
        std::map<std::array<long, 3>, size_t> first;
        std::vector<bool> meets(Paths.size(), false);
        for (size_t i = 0; i < Paths.size(); ++i)
            for (const V3 &p : Paths[i].P)
                if (const auto [at, fresh] = first.emplace(cell(p), i); !fresh && at->second != i) meets[i] = meets[at->second] = true;
        std::vector<bool> scrap(Paths.size(), false);
        for (size_t i = 0; i < Paths.size(); ++i) {
            double length = 0.0;
            for (size_t j = 0; j + 1U < Paths[i].P.size(); ++j) length += Between(Paths[i].P[j], Paths[i].P[j + 1U]);
            scrap[i] = !bears[i] && !meets[i] && length < 10.0;
        }
        return scrap;
    }
    void Leaves(Result &result, const std::vector<size_t> &group, const std::vector<Attached> &grown) {
        static const std::vector<V2> kIvy{{0.10, 0.0}, {-0.04, 0.24}, {0.24, 0.50}, {0.40, 0.33}, {0.66, 0.36}, {1.0, 0.0}, {0.66, -0.36}, {0.40, -0.33}, {0.24, -0.50}, {-0.04, -0.24}};
        static const std::vector<V2> kSmall{{0.04, 0.0}, {0.16, 0.46}, {0.60, 0.34}, {1.0, 0.0}, {0.60, -0.34}, {0.16, -0.46}};
        static const std::vector<V2> kOval{{0.0, 0.0}, {0.16, 0.22}, {0.45, 0.30}, {0.75, 0.17}, {1.0, 0.0}, {0.75, -0.17}, {0.45, -0.30}, {0.16, -0.22}};
        static const std::vector<V2> kHeart{{0.06, 0.0}, {-0.05, 0.16}, {0.03, 0.36}, {0.22, 0.45}, {0.46, 0.38}, {0.74, 0.18}, {1.0, 0.0}, {0.74, -0.18}, {0.46, -0.38}, {0.22, -0.45}, {0.03, -0.36}, {-0.05, -0.16}};
        static const std::vector<V2> kLarge{{0.06, 0.0}, {-0.05, 0.14}, {0.0, 0.32}, {0.13, 0.43}, {0.30, 0.45}, {0.50, 0.38}, {0.70, 0.24}, {0.87, 0.09}, {1.0, 0.0},
                                            {0.87, -0.09}, {0.70, -0.24}, {0.50, -0.38}, {0.30, -0.45}, {0.13, -0.43}, {0.0, -0.32}, {-0.05, -0.14}};
        static const std::vector<V2> kStar{{0.10, 0.0}, {-0.07, 0.24}, {0.13, 0.24}, {0.29, 0.50}, {0.45, 0.24}, {0.64, 0.21}, {1.0, 0.0}, {0.64, -0.21}, {0.45, -0.24}, {0.29, -0.50}, {0.13, -0.24}, {-0.07, -0.24}};
        const std::vector<V2> &usual = How.Shape == LeafShape::Star ? kStar : How.Shape == LeafShape::Ivy ? kIvy : How.Shape == LeafShape::SmallIvy ? kSmall : How.Shape == LeafShape::Heart ? kHeart : kOval;
        for (size_t number = 0; number < Buds.size(); ++number) {
            const Leaf &bud = Buds[number];
            const V3 on = grown[number].On;
            const double distant = grown[number].Distant;
            if (distant > 90.0) continue;
            if (bud.Paint != nullptr) {
                Blade(result.Groups[group[bud.Card]], bud, on, distant);
                continue;
            }
            const double size = bud.Size;
            const std::vector<V2> &shape = &usual == &kHeart && size > 9.0 ? kLarge : usual;   // (its outline shows)
            const V3 v = Add(bud.P, on, -1.0), n = Scale(bud.N, How.Climbs || Lots.Next() < 0.5 ? 1.0 : -1.0), down{0.0, -1.0, 0.0};
            V3 across = Cross(n, down);
            across = Length(across) > 1.0e-3 ? Unit(across) : V3{1.0, 0.0, 0.0};
            const double aside = How.Spread < 0.5 ? Lots.Normal(How.Spread) : How.Spread * Lots.In(0.7, 1.3) * (Dot(v, across) < 0.0 ? -1.0 : 1.0);
            const V3 way = Unit(Add(Add(Add(Scale(down, How.Droop), v, 0.8 / std::max(distant, 1.0e-6) * std::min(1.0, distant / (size * 0.35))), n, Lots.In(0.05, 0.30)), across, aside));
            const int leaf = AnyLeaf(bud.Kind);
            Group &to = result.Groups[group[bud.Card]];
            // On a wall nothing stands far out from it: what would is pressed back
            const double free = std::max(3.0, Dot(Add(on, bud.Under, -1.0), bud.N) + 0.3);   // (its stem stays where it is)
            const auto pressed = [&](const V3 &p) {
                if (!How.Climbs) return p;
                const double height = Dot(Add(p, bud.Under, -1.0), bud.N), most = std::max(5.0 - free, 0.4);
                return height > free ? Add(p, bud.N, free + most * (1.0 - std::exp(-(height - free) / most)) - height) : p;
            };
            V3 base = on;
            if (distant > 0.55 * size) {
                base = pressed(Add(bud.P, way, -0.45 * size));
                Stalk(to, bud, on, base, way, pressed);
            }
            const V3 face = Unit(Add(Add(n, V3{0.0, 1.0, 0.0}, Lots.In(0.0, 0.45)), across, Lots.Normal(0.35)));
            const V3 z = Unit(Add(face, way, -Dot(face, way))), y = Cross(z, way);
            const double root = shape[0][0] + std::max(0.45 / size, 0.08);   // this far along it is where it meets its stem
            const V3 from = Add(Add(base, way, -size * root), z, size * 0.14 * root * root);
            const double light = Lots.In(0.80, 1.08);
            const auto point = [&](const V2 &p) {
                return pressed(Add(Add(Add(from, way, size * p[0]), y, size * p[1]), z, size * (std::abs(p[1]) * 0.16 - 0.14 * p[0] * p[0])));
            };
            const auto st = [&](const V2 &p) { return OnLeaf(leaf, p[0], p[1]); };
            const V3 &colour = bud.Colour;
            to.FineParts.push_back(to.Fine.size());
            const V2 middle{0.45, 0.0};
            for (size_t i = 0; i < shape.size(); ++i) {
                const V2 &a = shape[(i + 1U) % shape.size()], &b = shape[i];
                const V3 p0 = point(middle), p1 = point(a), p2 = point(b);
                V3 facing = Unit(Cross(Add(p1, p0, -1.0), Add(p2, p0, -1.0)));
                const bool turned = Dot(facing, z) < 0.0;
                if (turned) facing = Scale(facing, -1.0);
                const double lit = light * Shade(Unit(Add(Scale(facing, 0.35), z, 0.65)));
                Corner corners[3] = {Make(bud.Card, p0, st(middle), colour, lit * 0.88), Make(bud.Card, p1, st(a), colour, lit), Make(bud.Card, p2, st(b), colour, lit)};
                if (turned) std::swap(corners[1], corners[2]);
                to.Fine.insert(to.Fine.end(), corners, corners + 3);
                if (TwoSided) continue;
                std::swap(corners[1], corners[2]);
                to.Fine.insert(to.Fine.end(), corners, corners + 3);
            }
        }
    }
};

} // namespace Detail

// Whether a texture pack's picture has a say in its shape
inline bool FollowsPack(const Plant &how) { return how.Fills > 0.0 || how.Packed != nullptr; }

// Whether a triangle shows one of these parts of its picture
inline bool Shows(const std::vector<std::array<float, 4>> &parts, const Triangle &triangle) {
    float s = (triangle[0].St[0] + triangle[1].St[0] + triangle[2].St[0]) / 3.0F, t = (triangle[0].St[1] + triangle[1].St[1] + triangle[2].St[1]) / 3.0F;
    s -= std::floor(s), t -= std::floor(t);
    return parts.empty() || std::any_of(parts.begin(), parts.end(), [&](const auto &r) { return s >= r[0] && s <= r[1] && t >= r[2] && t <= r[3]; });
}
// pack: the texture pack's picture in its place, if any; twoSided: the game draws this card from both sides
inline Result Build(const std::vector<Triangle> &flat, const Plant &how, const Picture &picture, const Picture &pack, std::span<const Surface> room, bool twoSided) {
    if (!picture.Valid() || flat.empty()) return {};
    if (!how.Strands.empty()) {
        if (std::none_of(flat.begin(), flat.end(), [&](const Triangle &triangle) { return Shows(how.Where, triangle); })) return {};
        std::vector<Surface> solid(room.begin(), room.end());
        for (const Triangle &triangle : flat) {
            auto &surface = solid.emplace_back();
            for (size_t c = 0; c < 3U; ++c) std::copy(triangle[c].Position, triangle[c].Position + 3, surface[c].begin());
        }
        const Detail::Room around(solid);
        const Plant &shown = pack.Valid() && how.Packed != nullptr ? *how.Packed : how;
        return Detail::Grower(shown, Detail::CutOut(shown, picture, picture.Width, true), {}, around, twoSided).Grow(flat);
    }
    const Detail::Room around(room);
    if (how.Packed != nullptr && pack.Valid()) return Detail::Grower(*how.Packed, Detail::Reduced(pack, picture.Width, picture.Height), {}, around, twoSided).Grow(flat);
    return Detail::Grower(how, picture, pack, around, twoSided).Grow(flat);
}

} // namespace Oot3dVrSolid
