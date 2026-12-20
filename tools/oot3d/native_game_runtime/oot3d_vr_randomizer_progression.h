// Monotone route search for new games. Rewards and doors use the same tables
// as the runtime patches. Existing seed records are regenerated independently.
#pragma once
#include "oot3d_vr_randomizer.h"

namespace Oot3dA32Window::Randomizer::Progression {

// Scene numbers for the EUR 3DS layout. Abstract the unshuffled paths inside
// a scene into milestones. Do not treat every check as available at the door.
enum Area : unsigned {
    Tree, Cavern, Jabu, ForestTemple, FireTemple, WaterTemple, SpiritTemple, ShadowTemple, Well, Ice,
    Mido = 40, Home = 52, Temple = 67, Field = 81, Village, Graveyard, River, Kokiri, Meadow, Lake,
    Domain, Fountain, Valley, Woods, Colossus, Fortress, Wasteland, Castle, Trail, Crater, Goron,
    Ranch, Ruins, AreaCount
};
enum Age : unsigned { Child, Adult };
enum Time : uint8_t { Day = 1, Night = 2, Both = Day | Night };
enum Event : unsigned {
    Shield, Emerald, WeirdEgg, Chicken, Lullaby, Saria, Bracelet, Ruby, Bottle, Scale, Letter, Sapphire, TimeSong,
    Light, Hook, Magic, DinsFire, BlueFire, Tunic, ForestClear, Pedestal, Storms, WellDrained,
    FireClear, ZoraTunic, Longshot, WaterClear, Nocturne, Hover, ShadowClear,
    Membership, Requiem, Gauntlets, Mirror, SpiritClear, LightArrows, Trials, Ending, EventCount
};
constexpr uint64_t Flag(Event e) { return uint64_t{1} << e; }
static_assert(EventCount <= 64 && Rewards{}.size() <= 64);

// Native keys remain in their home dungeon. A value is the total obtainable
// on a full traversal, including loose keys. The prefix gates below use
// cumulative counts, never a spendable balance shared across dungeons.
using KeyCounts = std::array<unsigned, 6>;
constexpr KeyCounts NativeKeys[2] = {{5,8,6,5,5,3}, {6,5,2,7,6,2}};
struct World {
    HousePlan houses;
    KeyCounts keys;
    uint64_t unavailable = 0;
    bool allowReturn = true;
    bool allowWaiting = true;
};
inline World BuildWorld(Layout layout, uint32_t seed) {
    return {PlanHouses(seed, layout.Pool), NativeKeys[layout.Mq]};
}

struct Result {
    std::array<std::array<uint8_t, AreaCount>, 2> access{};
    std::array<uint8_t, Rewards{}.size()> sphere{};
    std::array<uint8_t, EventCount> when{};
    // The step which first gave each tool, and first reached each area by day
    // and by night. Zero with access set means open from the start. For reports.
    std::array<uint8_t, 8> toolWhen{};
    std::array<std::array<std::array<uint8_t, 2>, AreaCount>, 2> accessWhen{};
    KeyCounts obtained{};
    uint64_t events = 0;
    unsigned tools = 0, checks = 0, rounds = 0;
    bool Has(Event event) const { return (events & Flag(event)) != 0; }
    bool Complete(Layout layout) const {
        if (!Has(Ending) || checks != layout.Size() || tools != 255) return false;
        for (const auto& reach : access)
            for (const auto& door : AllInteriors)
                if (reach[door.Route.Scene] != Both) return false;
        return true;
    }
};

inline Result Explore(Layout layout, uint32_t seed, const Rewards& items, const World& world) {
    Result r;
    if (!ResolveStarting(layout, seed)) return r;
    const unsigned pool = layout.Pool;
    if (!seed || seed > MaxSeed || !ValidOptions(pool) || !world.houses.Valid()) return r;
    // No early adult loot is required. Verify every permitted early return
    // independently before exploring the child's route, including both reloads.
    if (StartsAdult(seed, pool)) {
        if (!world.allowReturn || !ReturnArea(StartPoint(seed, pool).scene) ||
            !ReturnArea(Home) || !ReturnArea(Temple)) return r;
        r.access[Child][Home] = Day;
    } else {
        const auto minutes = OpeningTime(seed, pool).minutes;
        r.access[Child][(pool & ForestStart) ? Kokiri : Home] = minutes >= 390 && minutes < 1080 ? Day : Night;
    }
    r.tools = InitialTools(layout.Extras);
    if (pool & StartShield) r.events |= Flag(Shield);
    auto& c = r.access[Child];
    auto& a = r.access[Adult];
    const auto has = [&](Event e) { return r.Has(e); };
    const auto tool = [&](uint8_t item) { return (r.tools & Ability(item)) != 0; };
    // Track the accessible prefix of each unchanged key route. Later keys
    // cannot be used to justify the dungeon item that makes them accessible.
    const auto collect = [&](Area area, bool accessible, unsigned limit = 255) {
        if (!accessible) return;
        const auto i = area - ForestTemple;
        r.obtained[i] = std::max(r.obtained[i], std::min(world.keys[i], limit));
    };
    const auto keys = [&](Area area, unsigned count) {
        return r.obtained[area - ForestTemple] >= count;
    };
    const auto allKeys = [&](Area area) { return keys(area, NativeKeys[layout.Mq][area - ForestTemple]); };
    // Every successful pass adds a new time/area, event or check. Snapshot
    // rewards until the next pass so a chest cannot open its own route.
    for (;;) {
        const auto before = r.access;
        const auto oldKeys = r.obtained;
        const auto oldEvents = r.events;
        const auto oldChecks = r.checks;
        ++r.rounds;
        const auto grant = [&](Event e, bool condition) {
            if (condition && !has(e) && !(world.unavailable & Flag(e))) {
                r.events |= Flag(e);
                r.when[e] = uint8_t(r.rounds);
            }
        };

        for (auto& reach : r.access) {
            const auto link = [&](unsigned from, unsigned to, bool condition = true) {
                if (condition) reach[to] |= reach[from];
            };
            for (unsigned i = 0; i < AllInteriors.size(); ++i) {
                const unsigned exterior = AllInteriors[i].OutsideScene;
                const unsigned room = AllInteriors[world.houses.Inside[i]].Route.Scene;
                link(exterior, room);
                link(room, exterior);
            }
            link(Kokiri, Woods);
            link(Woods, Meadow, has(Saria));
            link(Kokiri, Field, has(Emerald));
            link(Temple, Field, has(Light));
            if (reach[Field] && world.allowWaiting) reach[Field] = Both;
            for (auto dest : {Kokiri, Village, Lake, Ranch, Valley, River}) link(Field, dest);
            link(Village, Graveyard);
            link(Village, Trail, has(Lullaby));
            link(Trail, Goron);
            link(River, Domain, tool(Bombs) && has(Lullaby));
            link(Domain, Fountain, has(Letter));
        }
        c[Castle] |= c[Field] & Day;
        c[Temple] |= c[Field] & Day;
        // A child can buy the shield with renewable forest rupees. A fixed
        // tool can be picked up in its native dungeon before defeating the boss.
        grant(Shield, c[Kokiri]);
        if (tool(Sword) && has(Shield) && (!(pool & 2U) || tool(Sling))) c[Tree] |= c[Kokiri];
        grant(Emerald, c[Tree] && tool(Sling));
        grant(WeirdEgg, c[Castle] && has(Emerald));
        grant(Chicken, has(WeirdEgg) && (c[Field] & Night) && (c[Field] & Day));
        grant(Lullaby, (c[Castle] & Day) && has(Chicken));
        grant(Saria, c[Woods] && has(Lullaby));
        grant(Bracelet, c[Goron] && has(Saria));
        if (has(Bracelet) && (!(pool & 4U) || tool(Bombs))) c[Cavern] |= c[Trail];
        grant(Ruby, c[Cavern] && tool(Bombs));
        grant(Bottle, c[Village] & Day);
        grant(Scale, c[Domain] && has(Ruby));
        grant(Letter, c[Lake] && has(Scale) && c[Domain]);
        if (has(Bottle) && has(Letter) && (!(pool & 8U) || tool(Boom))) c[Jabu] |= c[Fountain];
        grant(Sapphire, c[Jabu] && tool(Boom) && tool(Sling));
        grant(Magic, c[Trail] && tool(Bombs) && has(Lullaby));
        grant(DinsFire, c[Castle] && tool(Bombs) && has(Magic));
        grant(TimeSong, c[Field] && has(Emerald) && has(Ruby) && has(Sapphire));
        grant(Light, c[Temple] && has(TimeSong));
        if (has(Light)) a[Temple] |= Day;

        grant(Hook, a[Graveyard] && has(TimeSong));
        grant(Storms, a[Village] && has(TimeSong));
        grant(Tunic, a[Goron] && tool(Bombs));
        if (has(Hook)) a[ForestTemple] |= a[Meadow];
        if (has(Hook) && has(Bottle) && has(TimeSong)) a[Ice] |= a[Fountain];
        grant(BlueFire, a[Ice] && has(Bottle) && (!layout.Mq || has(Letter)));
        grant(ZoraTunic, a[Domain] && has(BlueFire));
        const unsigned toBow = layout.Mq ? 2 : 3;
        const unsigned toHammer = layout.Mq ? 1 : 7;
        collect(ForestTemple, a[ForestTemple], tool(Bow) ? 255 : toBow);
        grant(ForestClear, a[ForestTemple] && tool(Bow) && allKeys(ForestTemple));
        grant(Pedestal, a[Temple] && has(ForestClear));
        grant(WellDrained, has(Pedestal) && has(Storms) && c[Village]);
        if (has(WellDrained) && has(Lullaby)) c[Well] |= c[Village];
        collect(Well, c[Well] && tool(Bombs) && tool(Boom));
        if (has(Tunic) && has(Hook)) a[Crater] |= a[Goron];
        if (tool(Bow) && has(DinsFire)) a[FireTemple] |= a[Crater];
        collect(FireTemple, a[FireTemple], tool(Hammer) ? 255 : toHammer);
        grant(FireClear, a[FireTemple] && tool(Hammer) && allKeys(FireTemple));
        if (has(ZoraTunic) && has(Hook) && tool(IronBoots) && tool(Bow)) a[WaterTemple] |= a[Lake];
        const unsigned toLongshot = layout.Mq ? 1 : 4;
        collect(WaterTemple, a[WaterTemple] && has(Lullaby), has(Longshot) ? 255 : toLongshot);
        grant(Longshot, a[WaterTemple] && keys(WaterTemple, toLongshot));
        grant(WaterClear, a[WaterTemple] && has(Longshot) && allKeys(WaterTemple));
        grant(Nocturne, a[Village] && has(ForestClear) && has(FireClear) && has(WaterClear));
        if (has(Nocturne) && has(DinsFire) && tool(Lens)) a[ShadowTemple] |= a[Graveyard];
        grant(Hover, a[ShadowTemple] && tool(Bow));
        collect(ShadowTemple, a[ShadowTemple] && has(Hover));
        grant(ShadowClear, a[ShadowTemple] && has(Hover) && allKeys(ShadowTemple));
        if (has(Longshot)) a[Fortress] |= a[Valley];
        grant(Membership, a[Fortress] && tool(Bow));
        if (has(Membership)) a[Wasteland] |= a[Fortress];
        if (tool(Lens) && has(Magic) && has(Longshot)) a[Colossus] |= a[Wasteland];
        grant(Requiem, a[Colossus]);
        if (has(Pedestal) && has(Requiem)) c[Colossus] |= c[Temple];
        if (tool(Boom) && tool(Bombs)) c[SpiritTemple] |= c[Colossus];
        collect(SpiritTemple, c[SpiritTemple], 1);
        grant(Gauntlets, c[SpiritTemple] && has(DinsFire) && keys(SpiritTemple, 1));
        if (has(Gauntlets)) a[SpiritTemple] |= a[Colossus];
        collect(SpiritTemple, a[SpiritTemple] && has(Longshot));
        grant(Mirror, a[SpiritTemple] && has(Longshot) && allKeys(SpiritTemple));
        grant(SpiritClear, a[SpiritTemple] && has(Mirror));
        grant(LightArrows, a[Temple] && has(Light) && has(ForestClear) && has(FireClear) &&
                           has(WaterClear) && has(SpiritClear) && has(ShadowClear));
        if (has(LightArrows)) a[Ruins] |= a[Field];
        grant(Trials, a[Ruins] && has(Magic) && has(Mirror) && has(Hover) && has(Longshot) &&
                      tool(Hammer) && tool(Bow) && tool(Lens) && has(BlueFire));
        grant(Ending, has(Trials) && has(LightArrows) && has(Light));

        // These four gates describe access to the equipment chests, not
        // completion. In particular, the Bow can come from the Ice Cavern.
        const bool gear[4] = {
            a[ForestTemple] && keys(ForestTemple, toBow),
            a[FireTemple] && keys(FireTemple, toHammer),
            c[Well] && (!layout.Mq || allKeys(Well)),
            a[Ice] && has(BlueFire)
        };
        unsigned found = 0;
        if (!(pool & DungeonGear))
            for (unsigned i = 0; i < 4; ++i)
                if (gear[i]) found |= Ability(Gear[layout.Mq][i].Item());
        for (unsigned i = 0; i < layout.Size(); ++i) {
            if (r.sphere[i]) continue;
            const unsigned scene = layout[i].Scene;
            bool available = false;
            if (i >= layout.MainSize() && i < layout.GuideStart()) available = gear[i-layout.MainSize()];
            else if (scene == Kokiri || scene == Mido || scene <= Jabu) available = c[scene] != 0;
            else if (scene == Ice) available = has(BlueFire);
            else if (scene == Well) available = c[Well] && allKeys(Well);
            else if (scene >= ForestTemple && scene <= ShadowTemple) {
                constexpr Event cleared[] = {ForestClear, FireClear, WaterClear, SpiritClear, ShadowClear};
                // Supplies and guides cannot unlock routes. Count them once the
                // dungeon can be cleared rather than guessing a room shortcut.
                available = has(cleared[scene-ForestTemple]);
            }
            if (!available) continue;
            r.sphere[i] = uint8_t(r.rounds);
            ++r.checks;
            found |= Ability(items[i]);
        }
        const auto oldTools = r.tools;
        r.tools |= found;
        for (unsigned i = 0; i < r.toolWhen.size(); ++i)
            if ((r.tools & ~oldTools) & (1U << i)) r.toolWhen[i] = uint8_t(r.rounds);
        for (unsigned age = 0; age < 2; ++age)
            for (unsigned area = 0; area < AreaCount; ++area)
                for (unsigned time = 0; time < 2; ++time)
                    if ((r.access[age][area] & ~before[age][area]) & (1U << time))
                        r.accessWhen[age][area][time] = uint8_t(r.rounds);
        if ((r.access == before && r.events == oldEvents && r.checks == oldChecks &&
             r.obtained == oldKeys && r.tools == oldTools) ||
            r.Complete(layout)) return r;
    }
}

inline bool Validate(Layout layout, uint32_t seed, Rewards& items) {
    if (!Generate(layout, seed, items)) return false;
    return Explore(layout, seed, items, BuildWorld(layout, seed)).Complete(layout);
}
} // namespace Oot3dA32Window::Randomizer::Progression
