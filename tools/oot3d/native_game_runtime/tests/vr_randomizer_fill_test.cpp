// The full item shuffle: what is in the pool, that every game can be finished, and
// that each restriction holds.
#include "../oot3d_vr_randomizer_fill.h"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <cstdio>
#include <map>
#include <string>

using namespace Oot3dA32Window::Randomizer;
using namespace Oot3dA32Window::Randomizer::Logic;

static const char* NameOf(uint16_t item) { return Names[ItemNames[item]]; }

// For check_item_pool.py: settings in, what is shuffled out
static int PrintPools() {
    for (;;) {
        int v[46];
        for (int& n : v) if (std::scanf("%d", &n) != 1) return 0;
        unsigned i = 1;
        Shuffle how;
        for (auto* range : {&how.Maps, &how.Compasses, &how.Keys, &how.BossKeys, &how.GanonsKey, &how.HideoutKeys, &how.GameKeys, &how.Rewards})
            *range = Range(v[i++]);
        how.Goal = GanonKey(v[i++]);
        how.Song = Songs(v[i++]);
        how.Tokens = Part(v[i++]);
        how.Size = PoolSize(v[i++]);
        how.Trap = Traps(v[i++]);
        for (auto* on : {&how.Scrubs, &how.Cows, &how.Sword, &how.Ocarinas, &how.Card, &how.Beans, &how.Merchants, &how.Frogs,
                         &how.HundredTokens, &how.Loach, &how.FortressHeart, &how.AdultTrades, &how.SkipZelda}) *on = v[i++] != 0;
        how.ChildTrades = uint16_t(v[i++]);
        how.AdultTrade = uint16_t(v[i++]);
        how.TriforcePieces = uint8_t(v[i++]);
        how.Rings = uint16_t(v[i++]);
        how.RingsWithBossKey = v[i++] != 0;
        World world(v[0] != 0);
        world.Settings[zora_fountain] = uint16_t(v[i] == 2 ? Value::zora_fountain_open : v[i] == 1 ? Value::zora_fountain_adult : Value::zora_fountain_closed);
        ++i;
        world.Settings[gerudo_fortress] = uint16_t(v[i] == 2 ? Value::gerudo_fortress_open : v[i] == 1 ? Value::gerudo_fortress_fast : Value::gerudo_fortress_normal);
        ++i;
        how.BlueFireArrows = v[i++] != 0;
        constexpr Part parts[] = {Part::None, Part::Dungeons, Part::Overworld, Part::All};
        how.Loose = parts[v[i++]];
        how.Pots = parts[v[i++]];
        how.EmptyPots = v[i++] != 0;
        how.Crates = parts[v[i++]];
        how.EmptyCrates = v[i++] != 0;
        how.Hives = v[i++] != 0;
        how.Wonders = v[i++] != 0;
        how.Silver = Range(v[i++]);
        how.Pouches = uint32_t(v[i++]);
        // 0, or 1 and how many special deals each shop has
        how.Shops = v[i] != 0;
        how.Deals = v[i] > 1;
        for (unsigned slot = 0; slot < ShopPlaces; ++slot) if (int(slot % 8) >= 9 - v[i]) how.Prices[slot] = 100;
        ++i;
        how.Notes = v[i++] != 0;
        assert(i == std::size(v));
        Filler fill(world, how, 1);
        if (!fill.Collect({})) {
            std::printf("full:\n\n");
            continue;
        }
        const auto print = [](const char* what, const std::vector<uint16_t>& items) {
            std::printf("%s:", what);
            for (auto item : items) std::printf("%s|", NameOf(item));
            std::printf("\n");
        };
        print("pool", fill.Pool());
        print("dungeons", fill.DungeonPool());
        print("wares", fill.Wares());
        std::vector<uint16_t> start;
        for (unsigned item = 1; item < Item::Count_; ++item)
            if (Items[item].Kind != EventItem && std::strncmp(NameOf(uint16_t(item)), "Ocarina ", 8))
                start.insert(start.end(), fill.Game.Start[item], uint16_t(item));
        print("start", start);
        std::printf("\n");
    }
}

// So many traps, or such a share of the junk, as the player asks for
void CountTraps() {
    const auto traps = [](Traps kind, unsigned amount) {
        World world(false);
        Shuffle how;
        how.Trap = kind, how.TrapAmount = amount;
        Filler fill(world, how, 5);
        assert(fill.Collect({}));
        unsigned n = 0, junk = 0;
        for (auto item : fill.Pool()) n += item == Item::Ice_Trap, junk += item != Item::Ice_Trap && Filler::Junkish(item);
        return std::pair(n, junk);
    };
    const auto none = traps(Traps::Count, 0);
    assert(!none.first && none.second > 50);
    assert(traps(Traps::Count, 7) == std::pair(7U, none.second - 7));
    assert(traps(Traps::Count, 2000) == std::pair(none.second, 0U));
    assert(traps(Traps::Percent, 0) == none && traps(Traps::Percent, 100) == std::pair(none.second, 0U));
    assert(traps(Traps::Percent, 50).first == (none.second * 50 + 50) / 100);
}

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "pool")) return PrintPools();
    const unsigned seeds = argc > 1 ? unsigned(std::atoi(argv[1])) : 12;
    CountTraps();
    for (bool mq : {false, true}) {
        Shuffle how;
        unsigned throws = 0, failed = 0;
        const auto begun = std::chrono::steady_clock::now();
        for (unsigned seed = 1; seed <= seeds; ++seed) {
            bool good = false;
            for (unsigned n = 0; n < 10 && !good; ++n, ++throws) {
                World world(mq);
                if (seed % 4) world.Settings[open_door_of_time] = Value::open_door_of_time_sot;
                Filler fill(world, how, seed * 1000 + n);
                assert(fill.Collect({}));
                if (seed == 1 && !n && argc > 3) {
                    std::map<std::string, int> count;
                    for (auto item : fill.Pool()) ++count[NameOf(item)];
                    std::printf("%s pool: %u items, %u of dungeons\n", mq ? "Master Quest" : "Normal", unsigned(fill.Pool().size()), unsigned(fill.DungeonPool().size()));
                    if (argc > 2) for (const auto& [name, k] : count) std::printf("  %3d %s\n", k, name.c_str());
                }
                good = fill.Place();
                if (good) assert(fill.Finished());
                else if (argc > 2) {
                    std::printf("  seed %u.%u stuck: %s\n", seed, n, NameOf(fill.Stuck));
                    if (!fill.Stuck) {
                        const Search end(fill.Game);
                        for (auto p : fill.Placed) if (!end.Has(p)) std::printf("    out of reach: %s, %s\n", fill.Game.Name(p), NameOf(fill.Game.Holds[p]));
                    }
                }
            }
            failed += !good;
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count();
        std::printf("%s: %u seeds, %u throws, %u failed, %.0f ms a throw\n", mq ? "Master Quest" : "Normal", seeds, throws, failed, ms / throws);
    }
}
