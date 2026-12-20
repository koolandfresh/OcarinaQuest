// The goals: bridge, trials, finished dungeons, Ganon's key and the Triforce Hunt.
// vr_randomizer_goals_test [seeds]
#include "../oot3d_vr_randomizer_plan.h"
#include <bit>
#include <cstdio>
#include <cstdlib>

using namespace Oot3dA32Window::Randomizer;
namespace O = Settings;
namespace L = Logic;

namespace {
int failures = 0;
void Check(bool good, const char* what, const char* setup, unsigned seed, bool mq) {
    if (good) return;
    ++failures;
    std::printf("FAILED: %s (%s, seed %u, %s)\n", what, setup, seed, mq ? "MQ" : "Normal");
}
struct Setup {
    const char* Name;
    void (*Make)(O::Values&);
};
constexpr Setup Setups[] = {
    {"reference", [](O::Values&) {}},
    {"open bridge, no trials", [](O::Values& v) { v.Set(O::Bridge, O::BridgeOpen).Set(O::Trials, 0); }},
    {"stones, 3 trials", [](O::Values& v) { v.Set(O::Bridge, O::BridgeByStones).Set(O::BridgeStones, 1).Set(O::Trials, 3); }},
    {"rewards bridge, key by stones", [](O::Values& v) { v.Set(O::Bridge, O::BridgeByRewards).Set(O::BridgeRewards, 4).Set(O::GanonKey, O::GanonByStones); }},
    {"token bridge", [](O::Values& v) { v.Set(O::Bridge, O::BridgeByTokens).Set(O::BridgeTokens, 39).Set(O::Tokensanity, 3); }},
    {"heart bridge", [](O::Values& v) { v.Set(O::Bridge, O::BridgeByHearts).Set(O::BridgeHearts, 12 - 4); }},
    {"random bridge and trials", [](O::Values& v) { v.Set(O::Bridge, O::BridgeRandom).Set(O::TrialsRandom, 1); }},
    {"key in the scene", [](O::Values& v) { v.Set(O::GanonKey, O::GanonScene); }},
    {"key by tokens", [](O::Values& v) { v.Set(O::GanonKey, O::GanonByTokens).Set(O::GanonTokens, 29); }},
    {"key by hearts", [](O::Values& v) { v.Set(O::GanonKey, O::GanonByHearts).Set(O::GanonHearts, 6); }},
    {"key by rewards, rewards anywhere", [](O::Values& v) { v.Set(O::GanonKey, O::GanonByRewards).Set(O::ShuffleRewards, 6); }},
    {"hunt", [](O::Values& v) { v.Set(O::TriforceHunt, 1); }},
    {"short hunt, required only", [](O::Values& v) { v.Set(O::TriforceHunt, 1).Set(O::TriforceCount, 9).Set(O::TriforceGoal, 4).Set(O::Reachable, 2); }},
    {"two done", [](O::Values& v) { v.Set(O::EmptyMode, O::EmptyByCount); }},
    {"fire and deku done, keysanity", [](O::Values& v) {
        v.Set(O::EmptyMode, O::EmptyChosen).Switch(O::EmptyDungeons, 0, true).Switch(O::EmptyDungeons, 4, true).Set(O::SmallKeys, 6).Set(O::BossKeys, 6)
            .Set(O::Maps, 7).Set(O::Compasses, 7); }},
    {"three rewards done", [](O::Values& v) {
        v.Set(O::EmptyMode, O::EmptyByReward).Switch(O::EmptyRewards, 0, true).Switch(O::EmptyRewards, 3, true).Switch(O::EmptyRewards, 7, true); }},
    {"five done, bosses and dungeons mixed", [](O::Values& v) {
        v.Set(O::EmptyMode, O::EmptyByCount).Set(O::EmptyCount, 4).Set(O::BossDoors, 2).Set(O::DungeonDoors, 1).Set(O::OneMajor, 1); }},
    {"timesavers", [](O::Values& v) {
        v.Set(O::RauruGift, O::RauruForced).Set(O::ShuffleRewards, 6).Set(O::MaskQuest, 1).Set(O::Scarecrow, O::ScarecrowFree).Set(O::PlantBeans, 1)
            .Set(O::SkipRace, 1).Set(O::RutoReady, 1).Set(O::Cuccos, 0).Set(O::Poes, 0).Set(O::BlueArrows, 1); }},
    {"one done, own rewards", [](O::Values& v) { v.Set(O::EmptyMode, O::EmptyByReward).Switch(O::EmptyRewards, 4, true).Set(O::ShuffleRewards, 2); }},
};

void Try(const Setup& setup, unsigned seed, bool mq) {
    Layout layout{mq, 0};
    layout.Rules = O::Defaults();
    setup.Make(layout.Rules);
    Check(O::Valid(layout.Rules), "valid", setup.Name, seed, mq);
    Placement items, again;
    if (!L::Arrange(layout, seed, items)) return Check(false, "arranged", setup.Name, seed, mq);
    uint16_t done = 0, done2 = 0;
    std::vector<uint16_t> free, free2;
    const auto world = L::Restore(layout, seed, items, &done, &free);
    const auto goals = O::GoalsOf(layout.Rules, seed);
    const L::Search all(world);
    Check(all.Won(), "won", setup.Name, seed, mq);
    Check(L::Parse(Text(items), mq, again) && again == items, "text", setup.Name, seed, mq);
    (void)L::Restore(layout, seed, again, &done2, &free2);
    Check(done == done2 && free == free2, "the same again", setup.Name, seed, mq);
    const unsigned trials = unsigned(std::popcount(goals.Trials));
    if (!layout.Rules[O::TrialsRandom]) Check(trials == layout.Rules.Amount(O::Trials), "number of trials", setup.Name, seed, mq);
    const auto mode = layout.Rules[O::EmptyMode];
    const unsigned n = unsigned(std::popcount(done));
    if (mode == O::EmptyOff) Check(!done && free.empty(), "nothing done", setup.Name, seed, mq);
    if (mode == O::EmptyByCount) Check(n == layout.Rules.Amount(O::EmptyCount), "number of dungeons done", setup.Name, seed, mq);
    if (mode == O::EmptyChosen) Check(n == layout.Rules.Chosen(O::EmptyDungeons), "the chosen dungeons", setup.Name, seed, mq);
    if (mode != O::EmptyOff) Check(free.size() == n, "a reward for each", setup.Name, seed, mq);
    if (mode == O::EmptyByReward) {
        const bool own = layout.Rules[O::ShuffleRewards] == 2;
        unsigned chosen = 0;
        for (auto place : free)
            for (unsigned i = 0; i < std::size(L::RewardList); ++i)
                if (world.Holds[place] == L::RewardList[i]) chosen += layout.Rules.Has(O::EmptyRewards, i);
        // The Temple of Time's own is in no dungeon.
        Check(chosen == free.size() && chosen + 1 >= layout.Rules.Chosen(O::EmptyRewards) && (!own || chosen == 1), "the chosen rewards", setup.Name, seed, mq);
    }
    // Inside there is nothing of worth but what belongs there.
    const auto areas = L::Areas(world, L::LeadsOneWay);
    for (const auto& entry : items.Entries) {
        const auto& map = *world.Rules;
        const unsigned place = L::PlaceCoded(map, entry.Place), item = L::ItemCoded(entry.Item);
        const unsigned area = areas[map.Places[place].Region];
        const auto& info = L::Items[item];
        const bool inside = area >= L::FirstDungeon && ((done >> (area - L::FirstDungeon)) & 1);
        const bool own = info.Kind == L::MapItem || info.Kind == L::CompassItem || info.Kind == L::SmallKeyItem || info.Kind == L::BossKeyItem;
        const bool mine = own && info.Home >= L::FirstDungeon && ((done >> (info.Home - L::FirstDungeon)) & 1);
        if (inside) Check((own && info.Home == area) || info.Kind == L::RewardItem || !info.Advances, "nothing of worth", setup.Name, seed, mq);
        if (mine) Check(area == info.Home, "its own things inside", setup.Name, seed, mq);
    }
    unsigned pieces = 0;
    for (const auto& entry : items.Entries) pieces += L::ItemCoded(entry.Item) == L::Item::Triforce_Piece;
    Check(pieces == (layout.Rules[O::TriforceHunt] ? layout.Rules.Amount(O::TriforceCount) : 0U), "pieces", setup.Name, seed, mq);
    if (goals.Key.What == O::Needs::Triforces && !failures) {
        auto fewer = world;
        unsigned left = goals.Key.Count - 1;
        for (unsigned i = 0; i < fewer.Rules->PlaceCount; ++i)
            if (fewer.Holds[i] == L::Item::Triforce_Piece && !(left && left--)) fewer.Holds[i] = L::Item::None;
        Check(!L::Search(fewer).Won(), "not with one too few", setup.Name, seed, mq);
    }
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
    std::puts("Goals passed.");
}
