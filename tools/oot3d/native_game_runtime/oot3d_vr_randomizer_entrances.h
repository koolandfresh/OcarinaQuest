// Where shuffled ways lead, as OoT Randomizer 9.1 decides it. Ways are placed one
// by one. After each, everything which could be reached before must still be in
// reach with all items, and Link must never be stranded.
#pragma once
#include "oot3d_vr_randomizer_fill.h"
#include "oot3d_vr_randomizer_ways.h"

#include <bitset>

namespace Oot3dA32Window::Randomizer::Logic {

constexpr unsigned WayCount = std::size(Ways);
constexpr uint16_t NoWay = 0xffff;
constexpr unsigned WayBack(unsigned way) { return way ^ 1U; }
constexpr bool OneWay(WayKind kind) { return kind >= WayKind::OverworldOneWay; }
constexpr unsigned WayNamed(std::string_view from, std::string_view to) {
    for (unsigned i = 0; i < WayCount; ++i) if (Ways[i].From && from == Ways[i].From && to == Ways[i].To) return i;
    return WayCount;
}

// What is shuffled. The choices of a setting are in the order of its list.
struct Doors {
    uint8_t Interiors = 0;      // Simple, all
    uint8_t Dungeons = 0;       // Dungeons, also Ganon's
    uint8_t Bosses = 0;         // By age, all together
    bool Hideout = false, Grottos = false, Tower = false, Overworld = false, River = false, Owls = false, Songs = false,
         ChildSpawn = false, AdultSpawn = false;
    bool ClosedForest = false;
    bool Cows = false;          // A check which can be had from both sides of Impa's house
    // What opens the way to the end: these say which places must stay in reach
    bool NeedsRewards = false, NeedsTokens = false;

    bool Spawns() const { return ChildSpawn || AdultSpawn; }
    bool Any() const {
        return Interiors || Dungeons || Bosses || Hideout || Grottos || Tower || Overworld || River || Owls || Songs || Spawns();
    }
    // Link may come out of these as the other age, or at another time of day
    bool Wide() const { return Interiors > 1 || Overworld || Spawns(); }
};

// A way and the one whose far end it has taken
struct Detour {
    uint16_t Way, As;
    constexpr bool operator==(const Detour&) const = default;
};
using Detours = std::vector<Detour>;

struct WayMap {
    std::array<uint16_t, WayCount> Exit{}, To{};    // Exits of the map, and the regions they lead to
    std::array<uint16_t, MaxExits> Of{}, Owner{};   // The way of an exit, and the region it is in
    explicit WayMap(const World& world) {
        Of.fill(NoWay);
        std::array<uint16_t, WayCount> from{};
        for (unsigned i = 0; i < WayCount; ++i) {
            Exit[i] = NoWay;
            if (!Ways[i].From) continue;
            from[i] = uint16_t(world.Region(Ways[i].From));
            To[i] = uint16_t(world.Region(Ways[i].To));
            for (unsigned e = world.Rules->Regions[from[i]].Exit; e < world.Rules->Regions[from[i] + 1].Exit; ++e)
                if (world.Rules->Exits[e].To == To[i] && Of[e] == NoWay) {
                    Exit[i] = uint16_t(e);
                    Of[e] = uint16_t(i);
                    break;
                }
        }
        for (unsigned r = 0; r < world.Rules->RegionCount; ++r)
            for (unsigned e = world.Rules->Regions[r].Exit; e < world.Rules->Regions[r + 1].Exit; ++e) Owner[e] = uint16_t(r);
    }
};
inline const WayMap& WaysOf(const World& world) {
    static const WayMap maps[] = {WayMap(World(false)), WayMap(World(true))};
    return maps[world.Rules == &MqMap];
}
inline bool LeadsOneWay(const World& world, unsigned exit) {
    const auto way = WaysOf(world).Of[exit];
    return way != NoWay && OneWay(Ways[way].Kind);
}
// The area of each region while every way leads where it always did. Houses and
// holes belong to the land they are in.
inline const std::array<uint8_t, MaxRegions>& UsualAreas(bool mq) {
    static const std::array<std::array<uint8_t, MaxRegions>, 2> of{Areas(World(false), LeadsOneWay), Areas(World(true), LeadsOneWay)};
    return of[mq];
}
inline void Follow(World& world, const Detours& detours) {
    const auto& map = WaysOf(world);
    for (const auto& d : detours) world.Leads[map.Exit[d.Way]] = map.To[d.As];
}

class DoorShuffler {
    World& game;
    const Doors& rules;
    Dice& dice;
    const std::vector<uint16_t>& items;
    const WayMap& map;
    const bool strict;              // Everything stays in reach, not only what wins
    std::array<uint16_t, WayCount> as{};
    std::bitset<WayCount> moved;
    // A way's far end while nothing leads there yet. It counts as reached.
    enum Waiting : uint8_t { No, Waits, Shut };
    std::array<Waiting, WayCount> waiting{};
    struct Target { uint16_t Way; bool Free; };
    struct Pool { WayKind Kind; std::vector<uint16_t> From; std::vector<Target> To; };
    std::vector<Pool> lone;         // One-way pools
    std::vector<uint16_t> ensured;
    Detours placed;                 // One-way ones, which must not share an area

    static bool Child(unsigned way) { return Ways[way].Kind == WayKind::Spawn && Ways[way].Index == 0xbb; }
    std::vector<uint16_t> All(std::initializer_list<WayKind> kinds, bool there) const {
        std::vector<uint16_t> list;
        for (auto kind : kinds)
            for (unsigned i = 0; i < WayCount; i += 1 + there) if (Ways[i].From && Ways[i].Kind == kind) list.push_back(uint16_t(i));
        return list;
    }

    void Assume(bool any = true) {
        game.Assumed.clear();
        if (!any) return;
        for (unsigned i = 0; i < WayCount; ++i) if (waiting[i] == Waits) game.Assumed.push_back({map.To[i], 3});
        for (const auto& pool : lone) {
            if (std::none_of(pool.From.begin(), pool.From.end(), [&](auto w) { return as[w] == NoWay; })) continue;
            for (const auto& t : pool.To)
                if (t.Free) game.Assumed.push_back({map.To[t.Way], uint8_t(pool.Kind == WayKind::OwlDrop ? 1 : 3)});
        }
    }
    Search Everything() {
        Search all(game);
        all.Give(items);
        return all;
    }

    struct Links {
        std::vector<std::vector<uint16_t>> Into;
        Links(const World& world, const WayMap& map) : Into(world.Rules->RegionCount) {
            for (unsigned e = 0; e < world.Rules->ExitCount; ++e) if (world.Leads[e]) Into[world.Leads[e]].push_back(uint16_t(e));
            (void)map;
        }
    };
    unsigned AreaAt(const Links& links, unsigned region) const {
        std::vector<uint16_t> now{uint16_t(region)}, later;
        std::vector<bool> seen(game.Rules->RegionCount);
        for (std::size_t at = 0; at < now.size() || !later.empty();) {
            if (at == now.size()) {
                now = std::exchange(later, {});
                at = 0;
            }
            const unsigned r = now[at++];
            if (seen[r] || !r) continue;
            seen[r] = true;
            if (const auto area = game.Rules->Regions[r].Area) return area;
            for (auto e : links.Into[r]) (LeadsOneWay(game, e) ? later : now).push_back(map.Owner[e]);
        }
        return 0;
    }
    // Link can never take this exit at that age
    bool Never(const Links& links, unsigned exit, AgeIndex age, std::vector<uint16_t>& seen) const {
        seen.push_back(uint16_t(exit));
        if (const auto way = map.Of[exit]; way != NoWay) switch (Ways[way].Kind) {
        case WayKind::WarpSong: case WayKind::OverworldOneWay: case WayKind::Overworld: return false;
        case WayKind::OwlDrop: return age == AsAdult;
        case WayKind::Spawn: return Child(way) == (age == AsAdult);
        default: break;
        }
        for (auto into : links.Into[map.Owner[exit]])
            if (std::find(seen.begin(), seen.end(), into) == seen.end() && !Never(links, into, age, seen)) return false;
        return true;
    }
    bool NeverAs(const Links& links, unsigned way, unsigned target, AgeIndex age) const {
        std::vector<uint16_t> seen;
        if (Ways[WayBack(target)].From) seen.push_back(map.Exit[WayBack(target)]);
        return Never(links, map.Exit[way], age, seen);
    }
    // The way which now leads where another one did, other than a one-way one
    unsigned InsteadOf(unsigned target) const {
        if (!moved[target]) return target;
        for (unsigned i = 0; i < WayCount; ++i) if (Ways[i].From && as[i] == target && !OneWay(Ways[i].Kind)) return i;
        return NoWay;
    }
    bool SameArea(const Links& links, unsigned a, unsigned b) const {
        const unsigned x = InsteadOf(a), y = InsteadOf(b);
        if (x == NoWay || y == NoWay) return true;
        const unsigned area = AreaAt(links, map.Owner[map.Exit[x]]);
        return area && area == AreaAt(links, map.Owner[map.Exit[y]]);
    }

    bool Valid(unsigned way, bool reach) {
        static constexpr auto named = [](std::string_view from, std::string_view to) {
            const unsigned w = WayNamed(from, to);
            return w < WayCount ? uint16_t(w) : throw "no such way";
        };
        static constexpr uint16_t noChild[] = {
            named("OGC Great Fairy Fountain", "Castle Grounds"), named("GV Carpenter Tent", "GV Fortress Side"),
            named("Bongo Bongo Boss Room", "Shadow Temple Before Boss"), named("Twinrova Boss Room", "Spirit Temple Before Boss")},
            noAdult[] = {
            named("HC Great Fairy Fountain", "Castle Grounds"), named("HC Storms Grotto", "Castle Grounds"),
            named("Bongo Bongo Boss Room", "Shadow Temple Before Boss"), named("Twinrova Boss Room", "Spirit Temple Before Boss")},
            ganondorf = named("Phantom Ganon Boss Room", "Forest Temple Before Boss"),
            potionFront = named("Kakariko Village", "Kak Potion Shop Front"), potionBack = named("Kak Backyard", "Kak Potion Shop Back"),
            impaFront = named("Kakariko Village", "Kak Impas House"), impaBack = named("Kak Impas Ledge", "Kak Impas House Back");
        const Links links(game, map);
        const bool shortcut = game.Rules == &MqMap && game.Settings[shortcuts_Forest_Temple];
        const auto kept = [&](const auto& list, AgeIndex age) {
            const auto one = [&](unsigned forbidden) {
                // Whatever comes out there now, or the way itself while nothing is moved
                for (unsigned i = 0; i < WayCount; ++i) {
                    if (!Ways[i].From || (moved[i] ? as[i] : i) != forbidden) continue;
                    if (!NeverAs(links, i, moved[i] ? as[i] : i, age)) return false;
                }
                return true;
            };
            for (unsigned way : list) if (!one(way)) return false;
            return !shortcut || one(ganondorf);
        };
        if (!kept(noChild, AsChild) || !kept(noAdult, AsAdult)) return false;
        Assume();
        if (reach) {
            const auto all = Everything();
            if (strict || !all.Won()) for (auto place : ensured) if (!all.Has(place)) return false;
        }
        const auto kind = way == NoWay ? WayKind::Extra : Ways[way].Kind;
        const auto among = [&](std::initializer_list<WayKind> kinds) {
            return way == NoWay || std::find(kinds.begin(), kinds.end(), kind) != kinds.end();
        };
        if (rules.Interiors && among({WayKind::Interior, WayKind::SpecialInterior}) &&
            (!SameArea(links, potionFront, potionBack) || (rules.Cows && !SameArea(links, impaFront, impaBack)))) return false;
        const bool broad = among({WayKind::SpecialInterior, WayKind::Hideout, WayKind::Overworld, WayKind::OverworldOneWay, WayKind::Spawn,
                                  WayKind::WarpSong, WayKind::OwlDrop});
        if (rules.Wide() && broad) {
            // Somewhere to buy and cut grass from the very start
            const Search empty(game, Search::Walk{false, Item::None});
            const auto seen = [&](const Search& s, const char* name) {
                const auto r = game.Region(name);
                return s.At(r, AsChild) || s.At(r, AsAdult);
            };
            if (!seen(empty, "Kokiri Forest") && !seen(empty, "Kakariko Village")) return false;
            // Both ages can let time pass, and come back to the Master Sword
            const Search both(game, Search::Walk{true, Item::Time_Travel});
            for (auto age : {AsChild, AsAdult}) {
                bool passes = false;
                for (unsigned r = 0; r < game.Rules->RegionCount && !passes; ++r) passes = TimePasses(r) && both.At(r, age);
                if (!passes) return false;
            }
            const bool grown = game.Settings[starting_age] == Value::starting_age_adult;
            if (!both.At(game.Region("Temple of Time"), grown ? AsChild : AsAdult)) return false;
        }
        if ((rules.Interiors || rules.Overworld) && (broad || kind == WayKind::Interior)) {
            // A Link with only full bottles can always empty them
            const Search both(game, Search::Walk{true, Item::Time_Travel});
            if (!both.At(game.Region("Market Guard House"), AsAdult)) return false;
        }
        for (std::size_t i = 0; i < placed.size(); ++i)
            for (std::size_t j = 0; j < i; ++j) {
                if (Ways[placed[i].Way].Kind != Ways[placed[j].Way].Kind) continue;
                const unsigned a = AreaAt(links, map.To[placed[i].As]);
                if (a && a == AreaAt(links, map.To[placed[j].As])) return false;
            }
        return true;
    }
    bool TimePasses(unsigned region) const { return game.Rules->Regions[region].Time == 3; }

    void Connect(unsigned way, unsigned target) {
        game.Leads[map.Exit[way]] = map.To[target];
        as[way] = uint16_t(target);
        if (OneWay(Ways[way].Kind)) return;
        waiting[target] = No;
        game.Leads[map.Exit[WayBack(target)]] = map.To[WayBack(way)];
        as[WayBack(target)] = uint16_t(WayBack(way));
        waiting[WayBack(way)] = No;
    }
    Waiting Rest(unsigned way) const {
        // The way back out is not counted on to lead anywhere, or the search for a
        // good place would mistake the dungeon for one.
        if (way % 2 == 0) return Waits;
        const auto kind = Ways[way].Kind;
        const bool spirit = Ways[way].Index == 0x1e1;
        return ((kind == WayKind::Dungeon || kind == WayKind::Grotto || kind == WayKind::Grave) && !spirit) ||
               (kind == WayKind::Interior && rules.Interiors > 1) ? Shut : Waits;
    }
    void Undo(unsigned way, unsigned target) {
        game.Leads[map.Exit[way]] = 0;
        as[way] = NoWay;
        if (OneWay(Ways[way].Kind)) return;
        waiting[target] = Rest(target);
        game.Leads[map.Exit[WayBack(target)]] = 0;
        as[WayBack(target)] = NoWay;
        waiting[WayBack(way)] = Rest(WayBack(way));
    }

    bool Try(unsigned way, Target& target, Detours& done, bool reach) {
        const auto& a = Ways[way];
        const auto& b = Ways[target.Way];
        if (a.FromScene && a.FromScene == b.ToScene) return false;
        if (OneWay(a.Kind)) {
            const Links links(game, map);
            if (const unsigned area = AreaAt(links, map.To[target.Way]))
                for (const auto* list : {&std::as_const(done), &std::as_const(placed)})
                    for (const auto& d : *list)
                        if (Ways[d.Way].Kind == a.Kind && AreaAt(links, map.To[d.As]) == area) return false;
        }
        target.Free = false;
        Connect(way, target.Way);
        if (Valid(way, reach)) {
            done.push_back({uint16_t(way), target.Way});
            return true;
        }
        Undo(way, target.Way);
        target.Free = true;
        return false;
    }
    bool Place(std::vector<uint16_t> from, std::vector<Target>& to, Detours& done, bool reach) {
        dice.Mix(from);
        for (auto way : from) {
            if (as[way] != NoWay) continue;
            dice.Mix(to);
            bool good = false;
            for (auto& t : to) {
                // For two-way ways, whichever end is taken first takes the other with it.
                if (!t.Free || (!OneWay(Ways[way].Kind) && waiting[t.Way] == No)) continue;
                if ((good = Try(way, t, done, reach))) break;
            }
            if (!good) return false;
        }
        return true;
    }
    void Revert(const Detours& done, std::vector<Target>& to) {
        for (const auto& d : done) {
            Undo(d.Way, d.As);
            for (auto& t : to) if (t.Way == d.As) t.Free = true;
        }
    }
    bool Shuffle(const std::vector<uint16_t>& from, std::vector<Target>& to, bool all) {
        // Ways which an age or an hour can shut go first, while there is the most choice.
        std::vector<uint16_t> narrow, wide;
        {
            const auto before = waiting;
            for (const auto& t : to) {
                waiting[t.Way] = No;
                if (!OneWay(Ways[from[0]].Kind)) waiting[WayBack(t.Way)] = No;
            }
            std::vector<bool> free;
            for (auto& t : to) free.push_back(std::exchange(t.Free, false));
            Assume();
            const auto found = Everything();
            for (auto way : from) {
                const unsigned region = map.Owner[map.Exit[way]], rule = game.Rules->Exits[map.Exit[way]].Rule;
                bool open = true;
                for (auto age : {AsChild, AsAdult})
                    for (auto when : {InDay, InNight}) open = open && found.At(region, age, when) && found.Test(rule, age, region, when);
                (open ? wide : narrow).push_back(way);
            }
            waiting = before;
            for (std::size_t i = 0; i < to.size(); ++i) to[i].Free = free[i];
        }
        for (unsigned tries = 20; tries; --tries) {
            Detours done;
            if (Place(narrow, to, done, true) && Place(wide, to, done, all) && Valid(NoWay, true)) {
                if (OneWay(Ways[from[0]].Kind)) placed.insert(placed.end(), done.begin(), done.end());
                return true;
            }
            Revert(done, to);
        }
        return false;
    }

    // Some corners only have a warp to reach them by. One has to be left for each.
    bool Priorities() {
        struct Corner { std::array<const char*, 2> Regions; bool Spawns; };
        std::vector<Corner> corners;
        if (!rules.Songs) return true;
        if (strict || rules.NeedsTokens) corners.push_back({{"DMC Central Local", nullptr}, false});
        if (strict || rules.NeedsRewards || rules.NeedsTokens) corners.push_back({{"Graveyard Warp Pad Region", nullptr}, true});
        if (!rules.Dungeons && !rules.Overworld && rules.Interiors < 2 && (strict || rules.NeedsRewards || rules.NeedsTokens))
            corners.push_back({{"Desert Colossus", "Desert Colossus From Spirit Lobby"}, true});
        for (unsigned tries = 2; tries; --tries) {
            Detours done;
            bool good = true;
            for (const auto& corner : corners) if (!(good = Reserve(corner.Regions, corner.Spawns, done))) break;
            if (good) {
                placed = done;
                return true;
            }
            for (const auto& d : done) {
                Undo(d.Way, d.As);
                for (auto& pool : lone) if (pool.Kind == Ways[d.Way].Kind) for (auto& t : pool.To) if (t.Way == d.As) t.Free = true;
            }
        }
        return corners.empty();
    }
    bool Reserve(const std::array<const char*, 2>& regions, bool spawns, Detours& done) {
        const bool grave = spawns && !regions[1];
        std::vector<uint16_t> from;
        for (auto& pool : lone) if (spawns || pool.Kind != WayKind::Spawn) from.insert(from.end(), pool.From.begin(), pool.From.end());
        dice.Mix(from);
        for (auto way : from) {
            if (as[way] != NoWay) continue;
            const auto kind = Ways[way].Kind;
            const bool grown = kind == WayKind::Spawn && !Child(way);
            if (grown && !grave) continue;
            // The temple behind the graves asks for an adult, unless it is moved.
            if (!rules.Dungeons && grave && kind != WayKind::OverworldOneWay && kind != WayKind::WarpSong && !grown) continue;
            for (auto& pool : lone) {
                if (pool.Kind != kind) continue;
                for (auto& t : pool.To) {
                    const std::string_view to = Ways[t.Way].To;
                    if (t.Free && (to == regions[0] || (regions[1] && to == regions[1])) && Try(way, t, done, true)) return true;
                }
            }
        }
        return false;
    }

    // Nothing else may lead where a placed one does.
    void Retire() {
        for (auto& pool : lone)
            for (auto& t : pool.To)
                for (const auto& d : placed) if (d.As == t.Way) t.Free = false;
    }

    // A blue warp takes Link out of the dungeon which the boss's door is in, and out
    // of any dungeon around that one.
    void BlueWarps() {
        constexpr uint16_t bosses[][3] = {     // Out by the boss's door, out of its temple, its temple's blue warp
            {0x252, 0x209, 0x457}, {0xc5, 0x242, 0x47a}, {0x407, 0x221, 0x10e}, {0x24e, 0x215, 0x608},
            {0x175, 0x24a, 0x564}, {0x423, 0x21d, 0x60c}, {0x2b2, 0x205, 0x580}, {0x2f5, 0x1e1, 0x610}};
        const auto numbered = [](uint16_t index, bool blue) {
            for (unsigned i = 0; i < WayCount; ++i)
                if (Ways[i].From && Ways[i].Index == index && Ways[i].Grotto < 0 && (Ways[i].Kind == WayKind::BlueWarp) == blue) return i;
            return WayCount;
        };
        const auto ahead = [&](unsigned way) { return moved[way] ? unsigned(as[way]) : way; };
        for (const auto& boss : bosses) {
            unsigned out = ahead(numbered(boss[0], false));
            for (unsigned guard = 0; guard < std::size(bosses); ++guard)
                for (const auto& other : bosses) if (out == numbered(other[0], false)) { out = ahead(numbered(other[1], false)); break; }
            for (const auto& other : bosses) if (out == numbered(other[1], false)) { out = numbered(other[2], true); break; }
            const unsigned warp = numbered(boss[2], true);
            moved[warp] = true;
            as[warp] = uint16_t(out);
            game.Leads[map.Exit[warp]] = map.To[out];
        }
    }

public:
    DoorShuffler(World& world, const Doors& doors, Dice& roll, const std::vector<uint16_t>& pool, bool everything)
        : game(world), rules(doors), dice(roll), items(pool), map(WaysOf(world)), strict(everything) {}

    bool Run(Detours& out) {
        out.clear();
        if (!rules.Any()) return true;
        const auto& m = *game.Rules;
        {
            const auto all = Everything();
            for (unsigned i = 0; i < m.PlaceCount; ++i)
                if (m.Places[i].Check != 1 && m.Places[i].Kind != DropPlace && all.Has(i)) ensured.push_back(uint16_t(i));
        }
        as.fill(NoWay);
        const auto add = [&](WayKind kind, std::vector<uint16_t> from, std::initializer_list<WayKind> to, std::initializer_list<uint16_t> not_) {
            Pool pool{kind, std::move(from), {}};
            for (auto way : All(to, false)) {
                const auto bad = [&](uint16_t index) { return Ways[way].Index == index && Ways[way].Kind != WayKind::Spawn; };
                if (std::none_of(not_.begin(), not_.end(), bad)) pool.To.push_back({way, true});
            }
            lone.push_back(std::move(pool));
        };
        using K = WayKind;
        if (rules.River) add(K::OverworldOneWay, All({K::OverworldOneWay}, true),
                             {K::WarpSong, K::BlueWarp, K::OwlDrop, K::OverworldOneWay, K::Overworld, K::Extra}, {0x5f4});
        if (rules.Owls) add(K::OwlDrop, All({K::OwlDrop}, true),
                            {K::WarpSong, K::BlueWarp, K::OwlDrop, K::OverworldOneWay, K::Overworld, K::Extra}, {0x5f4});
        if (rules.Spawns()) {
            auto from = All({K::Spawn}, true);
            std::erase_if(from, [&](unsigned way) { return Child(way) ? !rules.ChildSpawn : !rules.AdultSpawn; });
            add(K::Spawn, from, {K::Spawn, K::WarpSong, K::BlueWarp, K::OwlDrop, K::OverworldOneWay, K::Overworld, K::Interior,
                                 K::SpecialInterior, K::Extra}, {0x564, 0x4f6, 0x457});
        }
        if (rules.Songs) add(K::WarpSong, All({K::WarpSong}, true),
                             {K::Spawn, K::WarpSong, K::BlueWarp, K::OwlDrop, K::OverworldOneWay, K::Overworld, K::Interior,
                              K::SpecialInterior, K::Extra}, {});
        std::vector<std::vector<uint16_t>> pools;
        constexpr unsigned gohma = WayNamed("Deku Tree Before Boss", "Queen Gohma Boss Room"),
                           deku = WayNamed("KF Outside Deku Tree", "Deku Tree Lobby");
        static_assert(gohma < WayCount && deku < WayCount);
        if (rules.Bosses) {
            auto child = All({K::ChildBoss}, true), adult = All({K::AdultBoss}, true);
            if (rules.Tower) for (auto way : All({K::SpecialBoss}, true)) adult.push_back(way);
            if (rules.ClosedForest) std::erase(child, gohma);
            if (rules.Bosses > 1) {
                child.insert(child.end(), adult.begin(), adult.end());
                pools.push_back(child);
            } else {
                pools.push_back(child);
                pools.push_back(adult);
            }
        }
        if (rules.Dungeons) {
            auto list = All({K::Dungeon}, true);
            // A closed forest with another dungeon in the Deku Tree would be no closed forest.
            if (rules.ClosedForest) std::erase(list, deku);
            if (rules.Dungeons > 1) for (auto way : All({K::DungeonSpecial}, true)) list.push_back(way);
            pools.push_back(list);
        }
        if (rules.Interiors) {
            auto list = All({K::Interior}, true);
            if (rules.Interiors > 1) for (auto way : All({K::SpecialInterior}, true)) list.push_back(way);
            if (rules.Hideout) for (auto way : All({K::Hideout}, true)) list.push_back(way);
            pools.push_back(list);
        }
        if (rules.Grottos) pools.push_back(All({K::Grotto, K::Grave}, true));
        if (rules.Overworld) pools.push_back(All({K::Overworld}, false));
        for (const auto& pool : lone) for (auto way : pool.From) moved[way] = true;
        for (const auto& pool : pools) for (auto way : pool) moved[way] = moved[WayBack(way)] = true;
        for (unsigned i = 0; i < WayCount; ++i) {
            if (!moved[i]) continue;
            game.Leads[map.Exit[i]] = 0;
            if (!OneWay(Ways[i].Kind)) waiting[i] = Rest(i);
        }
        if (!Priorities()) return false;
        Retire();
        for (auto& pool : lone) {
            if (!Shuffle(pool.From, pool.To, true)) return false;
            Retire();
            for (auto& t : pool.To) t.Free = false;
        }
        for (const auto& pool : pools) {
            std::vector<Target> to;
            for (auto way : pool) to.push_back({way, true});
            if (!Shuffle(pool, to, false)) return false;
        }
        BlueWarps();
        if (!Valid(NoWay, true)) return false;
        Assume(false);
        if (!Everything().Won()) return false;
        for (unsigned i = 0; i < WayCount; ++i)
            if (moved[i]) {
                if (as[i] == NoWay) return false;
                if (as[i] != i) out.push_back({uint16_t(i), as[i]});
            }
        return true;
    }
};

} // namespace Oot3dA32Window::Randomizer::Logic
