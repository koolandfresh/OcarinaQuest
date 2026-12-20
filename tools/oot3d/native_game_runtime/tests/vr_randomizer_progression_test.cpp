// Exercise the full new-game path independently of the legacy seed loader.
#include "../oot3d_vr_randomizer_code.h"
#include <bit>
#include <cassert>
#include <cstdio>

using namespace Oot3dA32Window::Randomizer;
using namespace Oot3dA32Window::Randomizer::Progression;

int main() {
    namespace S = Starting;
    assert(!S::Valid(S::RandomCount.Set(0, 1)));
    assert(!S::Valid(S::RandomCount.Set(S::RandomEnabled.Mask(), 11)));
    for (bool mq : {false, true}) {
        uint64_t first = 0;
        bool different = false;
        for (unsigned seed = 1; seed <= 256; ++seed) {
            const auto flags = S::RandomCount.Set(S::TypeMask | S::RandomEnabled.Mask(), 10);
            const Layout raw{mq, ItemsOnly | DungeonGear, 0, 0, flags};
            Layout resolved = raw;
            assert(ResolveStarting(resolved, seed));
            assert(!(resolved.Starter & (AllSongs | (1U << 12))));
            assert(!(resolved.Pool & (StartRupees | StartShield)));
            assert(!(resolved.Extras & (S::RandomMask | S::Chus.Mask() | S::Sticks.Mask() |
                                       S::Nuts.Mask() | S::Hearts.Mask())));
            assert(std::popcount(resolved.Starter) + S::Count(resolved.Extras) == 10);
            if (seed == 1) first = resolved.Extras;
            different |= first != resolved.Extras;
            Rewards a{}, b{};
            assert(Validate(raw, seed, a) && Validate(resolved, seed, b) && a == b);
            const auto code = ShareCode(raw, seed);
            assert(code.size() == 48 && code[0] == '0');
            Layout copy{mq};
            uint32_t replay = 0;
            assert(!ReadCode(code, mq, replay, copy.Pool, &copy.Excluded, &copy.Starter, &copy.Extras));
            assert(copy.Extras == flags && replay == seed);
            assert(ResolveStarting(copy, replay));
            assert(copy.Extras == resolved.Extras && copy.Pool == resolved.Pool && copy.Starter == resolved.Starter);
        }
        assert(different);
        auto full = S::Hearts.Set(S::RandomCount.Set(S::RandomEnabled.Mask(), 2), 17);
        for (auto item : S::Items) full = item.Set(full, item.maximum);
        Layout exhausted{mq, ItemsOnly | StartShield, 0, StarterMask, full};
        assert(!ResolveStarting(exhausted, 42));
        assert(exhausted.Extras == full && !(exhausted.Pool & StartRupees));
    }
    unsigned checked = 0;
    for (bool mq : {false, true}) {
        for (unsigned seed = 1; seed <= 4096; ++seed) {
            // Check the current menu defaults, independent guide settings,
            // and a settings-only replay with a different seed.
            {
                constexpr auto base = ItemsOnly | ExtraChests | DungeonGear;
                const unsigned rules = (seed & 1 ? base : base & ~1U) |
                    (seed % 3 == 0 ? TravelRules : seed % 3 == 1 ? TravelRules & ~MoveHome : 0U);
                const unsigned flags = ((seed / 2) % 16 << MapShift) | (seed & 32 ? MaxRupees : 0U);
                const Layout configured{mq, rules, 2U, flags};
                Rewards first{}, second{};
                assert(Validate(configured, seed, first));
                assert(Validate(configured, seed + 1, second));
                assert(!Ability(first[1]) && !Ability(second[1]));
                if (!(rules & 1)) assert(first[0] == Sword && second[0] == Sword);
                unsigned replayPool = 0, replayExcluded = 0, replayFlags = 0;
                uint32_t replaySeed = 0;
                assert(!ReadCode(ShareCode(configured, seed+1), mq, replaySeed, replayPool, &replayExcluded, &replayFlags));
                assert(replayPool == rules && replayExcluded == 2U && replayFlags == flags && replaySeed == seed+1);
                checked += 2;
            }
            // Mix each new control with existing rules and an exact location.
            const unsigned time = unsigned(seed % std::size(Times)) << TimeShift;
            const unsigned pool = time | DefaultPool | EnemyMask | DungeonGear | MixedDoors | RandomAge;
            const unsigned excluded = 1U << (seed % Layout{mq}.MainSize());
            const unsigned starter = (seed & 1) ? (1U << (seed % 25)) : 0;
            const Layout world{mq, pool, excluded, starter};
            Rewards generated{};
            assert(Validate(world, seed, generated));
            for (unsigned i = 0; i < world.MainSize(); ++i)
                if (excluded & (1U << i)) assert(!Ability(generated[i]));
            const auto code = ShareCode(world, seed);
            unsigned options = 0, disabled = 0, inventory = 0;
            uint32_t replay = 0;
            assert(!ReadCode(code, mq, replay, options, &disabled, &inventory));
            assert(replay == seed && options == pool && disabled == excluded && inventory == starter);
            ++checked;
            for (unsigned option : {DefaultPool, AllGuides, DungeonGear, Travel, OQ5Options,
                                    AdultStart, MixedDoors | RandomAge, OQ5Options | MixedDoors | AdultStart,
                                    RegionalStart | AdultStart, MixedDoors | CrossDoors,
                                    OQ5Options | RandomAge | MixedDoors | CrossDoors | RegionalStart}) {
                Layout l{mq, option};
                Rewards expected{}, actual{};
                assert(Generate(l, seed, expected));
                assert(Validate(l, seed, actual) && actual == expected);
                const auto route = BuildWorld(l, seed);
                const auto state = Explore(l, seed, actual, route);
                if (option & (RegionalStart | CrossDoors)) {
                    unsigned options = 0;
                    uint32_t number = 0;
                    const auto code = ShareCode(l, seed);
                    assert(code.size() == 16 && !ReadCode(code, mq, number, options));
                    assert(options == option && number == seed);
                    const auto start = StartPoint(seed, option);
                    if ((option & RegionalStart) && StartsAdult(seed, option)) {
                        assert(start.scene == Village || start.scene == Lake || start.scene == Ranch);
                        assert(start.entrance == Interiors[(seed-1)%4].Route.Out);
                    } else assert(start.scene == (option & ForestStart ? Kokiri : Home));
                    if (option & CrossDoors) {
                        unsigned moved = 0;
                        for (unsigned i = 0; i < ForestHouses.size(); ++i) {
                            const auto& room = AllInteriors[route.houses.Inside[i]];
                            moved += room.OutsideScene != Kokiri;
                            assert(route.houses.Outside(route.houses.Inside[i]) == i);
                        }
                        assert(moved == 3 && route.houses.Outside(2) < 5 && route.houses.Outside(4) < 5);
                    }
                }
                assert(state.Complete(l) && state.obtained == NativeKeys[mq]);
                for (unsigned i = 0; i < l.Size(); ++i) assert(state.sphere[i]);
                assert(state.when[Light] <= state.when[Pedestal]);
                assert(state.when[Pedestal] <= state.when[WellDrained]);
                assert(state.when[ShadowClear] <= state.when[Ending]);
                assert(state.when[SpiritClear] <= state.when[Ending]);
                for (const auto& age : state.access) {
                    for (const auto& door : Interiors) assert(age[door.Route.Scene] == Progression::Both);
                    for (const auto& door : ForestHouses) assert(age[door.Scene] == Progression::Both);
                }
                ++checked;
            }
        }
        const Layout l{mq, OQ5Options | AdultStart | MixedDoors};
        const unsigned seed = 123456;
        const auto world = BuildWorld(l, seed);
        Rewards items{};
        assert(Validate(l, seed, items));
        auto fails = [&](const World& w) {
            assert(!Explore(l, seed, items, w).Complete(l));
        };
        auto bad = world;
        bad.allowWaiting = false;
        fails(bad);
        assert(!Explore(l, seed, items, bad).Has(Chicken));
        bad = world;
        bad.allowReturn = false;
        fails(bad);
        bad = world;
        bad.houses.Inside[5] = bad.houses.Inside[6];
        fails(bad);
        bad = world;
        bad.houses.Inside[0] = bad.houses.Inside[4];
        fails(bad);
        for (unsigned i = 0; i < world.keys.size(); ++i) {
            bad = world;
            --bad.keys[i];
            fails(bad);
        }
        for (auto event : {Shield, Bottle, Lullaby, Saria, TimeSong, Hook, BlueFire, Pedestal, Storms,
                           DinsFire, Longshot, Nocturne, Gauntlets, Membership, Requiem, LightArrows, Trials}) {
            bad = world;
            bad.unavailable = Flag(event);
            if (event != Shield) fails(bad); // This preset already owns a shield.
        }
        // Force the Bow behind its own gate, without invoking the old pool filter.
        for (unsigned index : {1U, 2U}) {
            auto locked = items;
            auto first = locked.begin() + l.MainSize();
            std::iter_swap(std::find(first, first + 4, Bow), first + index);
            assert(!Explore(l, seed, locked, world).Complete(l));
        }
        for (unsigned index : {0U, 3U}) {
            auto moved = items;
            auto first = moved.begin() + l.MainSize();
            std::iter_swap(std::find(first, first + 4, Bow), first + index);
            assert(Explore(l, seed, moved, world).Complete(l));
        }
        auto noSword = items;
        *std::find(noSword.begin(), noSword.end(), Sword) = 0;
        auto failed = Explore(l, seed, noSword, world);
        assert(!failed.Has(Emerald) && !failed.access[Adult][Temple] && !failed.Has(Ending));
    }
    std::printf("Validated %u routes with unchanged placements and both quest layouts.\n", checked);
}
