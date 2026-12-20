// Things in rooms: pots, crates, loose rupees and hearts, beehives, wonder items, cows,
// scrubs and silver rupees, shuffled in full games.
// vr_randomizer_things_test [seeds]
#include "../oot3d_vr_randomizer_grants.h"
#include "../oot3d_vr_randomizer_plan.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>

using namespace Oot3dA32Window::Randomizer;
namespace O = Settings;
namespace L = Logic;

namespace {
int failures = 0;
struct Setup {
    const char* Name;
    void (*Make)(O::Values&);
};
void All(O::Values& v) {
    v.Set(O::LooseItems, 1).Set(O::Pots, 1).Set(O::EmptyPots, 1).Set(O::Crates, 1).Set(O::EmptyCrates, 1).Set(O::Cows, 1).Set(O::Hives, 1)
        .Set(O::Wonders, 1).Set(O::Scrubs, 1).Set(O::Loach, 1).Set(O::Tokensanity, 3);
}
constexpr Setup Setups[] = {
    {"pots", [](O::Values& v) { v.Set(O::Pots, 1); }},
    {"outdoor pots and crates", [](O::Values& v) { v.Set(O::Pots, 2).Set(O::EmptyPots, 1).Set(O::Crates, 2); }},
    {"dungeon crates and loose items", [](O::Values& v) { v.Set(O::Crates, 3).Set(O::EmptyCrates, 1).Set(O::LooseItems, 3); }},
    {"hives, wonders, cows, scrubs, loach", [](O::Values& v) {
        v.Set(O::Hives, 1).Set(O::Wonders, 1).Set(O::Cows, 1).Set(O::Scrubs, 3).Set(O::Loach, 2); }},
    {"silver rupees removed", [](O::Values& v) { v.Set(O::SilverRupees, O::SilverRemoved); }},
    {"silver rupees at home", [](O::Values& v) { v.Set(O::SilverRupees, 2); }},
    {"silver rupees regional, some pouches", [](O::Values& v) { v.Set(O::SilverRupees, 3).Set(O::PouchMode, O::PouchesRandom); }},
    {"silver pouches anywhere, all pouches", [](O::Values& v) { v.Set(O::SilverRupees, 6).Set(O::PouchMode, O::PouchesAll); }},
    {"silver rupees anywhere", [](O::Values& v) { v.Set(O::SilverRupees, 6); }},
    {"chest game keys anywhere", [](O::Values& v) { v.Set(O::GameKeys, 5); }},
    {"chest game keys in a ring", [](O::Values& v) { v.Set(O::GameKeys, 3).Set(O::RingMode, O::RingsAll); }},
    {"no chest game keys, no chu bag", [](O::Values& v) { v.Set(O::GameKeys, 0).Set(O::FreeBombchus, 0); }},
    {"everything", [](O::Values& v) { All(v); }},
    {"everything, everywhere", [](O::Values& v) {
        All(v);
        v.Set(O::SmallKeys, 6).Set(O::BossKeys, 6).Set(O::SilverRupees, 6).Set(O::GameKeys, 5).Set(O::ShuffleSongs, 2).Set(O::ShuffleRewards, 6)
            .Set(O::Interiors, 2).Set(O::Grottos, 1).Set(O::DungeonDoors, 1).Set(O::BossDoors, 2).Set(O::OverworldDoors, 1); }},
};

void Try(const Setup& setup, unsigned seed, bool mq) {
    const auto check = [&](bool good, const char* what) {
        if (good) return;
        ++failures;
        std::printf("FAILED: %s (%s, seed %u, %s)\n", what, setup.Name, seed, mq ? "MQ" : "Normal");
    };
    Layout layout{mq, 0};
    layout.Rules = O::Defaults();
    setup.Make(layout.Rules);
    const auto& rules = layout.Rules;
    check(O::Valid(rules), "valid");
    Placement items, again;
    const auto begun = std::chrono::steady_clock::now();
    if (!L::Arrange(layout, seed, items)) return check(false, "arranged");
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count();
    const auto world = L::Restore(layout, seed, items);
    const L::Search all(world);
    check(all.Won(), "won");
    check(L::Parse(Text(items), mq, again) && again == items, "text");
    const auto& map = *world.Rules;
    const auto areas = L::Areas(world, L::LeadsOneWay);
    std::array<bool, L::MaxPlaces> moved{};
    std::array<unsigned, L::MaxPlaces> found{};
    for (const auto& entry : items.Entries) {
        const unsigned place = L::PlaceCoded(map, entry.Place), item = L::ItemCoded(entry.Item);
        check(place < map.PlaceCount && item, "a place and an item");
        moved[place] = true;
        if (const int puzzle = L::PuzzleOf(uint16_t(item)); puzzle >= 0) {
            const bool pouch = L::SilverItems[puzzle].Pouch == item;
            found[unsigned(puzzle)] += pouch ? L::SilversIn(map, unsigned(puzzle)) : 1;
            const unsigned area = areas[map.Places[place].Region], home = L::Items[item].Home;
            if (rules[O::SilverRupees] == 2) check(area == home, "a silver rupee at home");
            if (rules[O::SilverRupees] == 3) check(L::ColourOf(area) == L::ColourOf(home), "a silver rupee in its region");
            check(AwardOf(uint16_t(item)).Do == Effect::Silver, "its award");
        }
        if (entry.Place && L::Items[item].Kind != L::ShopItem) check(AwardOf(uint16_t(item)).Valid(), L::Names[L::ItemNames[item]]);
    }
    if (rules[O::SilverRupees] >= 2)
        for (unsigned i = 0; i < std::size(L::SilverItems); ++i) check(found[i] == L::SilversIn(map, i), "every silver rupee");
    // Which places take part
    const auto part = [&](O::Field field, bool inside) { return rules[field] == 1 || rules[field] == (inside ? 3U : 2U); };
    unsigned counts[32]{};
    for (unsigned i = 0; i < map.PlaceCount; ++i) {
        const auto& place = map.Places[i];
        const bool inside = map.Regions[place.Region].Area >= L::FirstDungeon || place.Kind == L::BossPotPlace;
        const bool none = !place.Holds || place.Holds == L::Item::Deku_Shield;
        counts[place.Kind] += moved[i];
        switch (place.Kind) {
        case L::PotPlace: case L::BossPotPlace:
            check(moved[i] == (part(O::Pots, inside) && (!none || rules[O::EmptyPots])), world.Name(i));
            break;
        case L::CratePlace: check(moved[i] == (part(O::Crates, inside) && (!none || rules[O::EmptyCrates])), world.Name(i)); break;
        case L::RupeePlace: check(moved[i] == part(O::LooseItems, inside), world.Name(i)); break;
        case L::HivePlace: check(moved[i] == bool(rules[O::Hives]), world.Name(i)); break;
        case L::WonderPlace: check(moved[i] == bool(rules[O::Wonders]), world.Name(i)); break;
        case L::SilverPlace: check(moved[i] == (rules[O::SilverRupees] != O::SilverInPlace), world.Name(i)); break;
        default: break;
        }
        check(!moved[i] || place.Check > 1 || place.Kind == L::PotPlace || place.Kind == L::CratePlace, "a check of its own");
    }
    if (seed == 1) std::printf("  %s: %u things, %.0f ms\n", mq ? "MQ" : "Normal", unsigned(items.Entries.size()), ms);
}
} // namespace

int main(int argc, char** argv) {
    const unsigned seeds = argc > 1 ? unsigned(std::atoi(argv[1])) : 2;
    for (const auto& setup : Setups) {
        const int before = failures;
        for (unsigned seed = 1; seed <= seeds; ++seed) for (const bool mq : {false, true}) Try(setup, seed, mq);
        std::printf("%s: %s\n", setup.Name, failures == before ? "ok" : "bad");
        std::fflush(stdout);
    }
    if (failures) return std::printf("%d failed\n", failures), 1;
    std::puts("Things passed.");
}
