// Developer view of one seed. Full spoilers, so the game never includes or writes
// this. Everything is derived again from the seed and rules, without draws of its own.
#pragma once
#include "oot3d_vr_randomizer_locations.h"
#include "oot3d_vr_randomizer_code.h"
#include "oot3d_vr_randomizer_files.h"
#include "oot3d_vr_randomizer_spoiler.h"

#include <algorithm>
#include <cstdarg>
#include <string>
#include <utility>
#include <vector>

namespace Oot3dA32Window::Randomizer::Report {
using Progression::World;
using Progression::Result;

struct ItemName { uint8_t Id; const char* Name; };
constexpr ItemName ItemNames[] = {
    {0x04, "Bow"}, {0x05, "Slingshot"}, {0x06, "Boomerang"}, {0x0a, "Lens of Truth"}, {0x0d, "Megaton Hammer"},
    {0x27, "Kokiri Sword"}, {0x29, "Deku Shield"}, {0x2e, "Iron Boots"}, {0x32, "Bomb Bag"},
    {0x40, "Compass"}, {0x41, "Map"}, {0x48, "Recovery Heart"}, {0x49, "Arrows (5)"}, {0x4a, "Arrows (10)"},
    {0x4b, "Arrows (30)"}, {0x4c, "Rupee (1)"}, {0x4d, "Rupees (5)"}, {0x4e, "Rupees (20)"}, {0x55, "Rupees (50)"}
};
constexpr const char* Item(uint8_t id) {
    for (const auto& item : ItemNames) if (item.Id == id) return item.Name;
    return id ? "Unknown item" : "Nothing";
}
// In the order of the ability bits.
constexpr uint8_t Tools[] = {Sword, Sling, Bombs, Boom, Bow, Hammer, Lens, IronBoots};

constexpr const char* EventNames[] = {
    "Shield", "Kokiri Emerald", "Weird Egg", "Chicken", "Zelda's Lullaby", "Saria's Song", "Goron's Bracelet",
    "Goron Ruby", "Bottle", "Silver Scale", "Ruto's Letter", "Zora Sapphire", "Song of Time", "Light Medallion",
    "Hookshot", "Magic", "Din's Fire", "Blue Fire", "Goron Tunic", "Forest Temple cleared", "Return to child",
    "Song of Storms", "Well drained", "Fire Temple cleared", "Zora Tunic", "Longshot", "Water Temple cleared",
    "Nocturne of Shadow", "Hover Boots", "Shadow Temple cleared", "Gerudo Card", "Requiem of Spirit",
    "Silver Gauntlets", "Mirror Shield", "Spirit Temple cleared", "Light Arrows", "Ganon's trials", "Ending"
};
static_assert(std::size(EventNames) == Progression::EventCount);

struct AreaName { unsigned Scene; const char* Name; };
constexpr AreaName AreaNames[] = {
    {0, "Deku Tree"}, {1, "Dodongo's Cavern"}, {2, "Jabu Jabu's Belly"}, {3, "Forest Temple"}, {4, "Fire Temple"},
    {5, "Water Temple"}, {6, "Spirit Temple"}, {7, "Shadow Temple"}, {8, "Bottom of the Well"}, {9, "Ice Cavern"},
    {38, "Know-It-All Brothers' house"}, {39, "Twins' house"}, {40, "Mido's house"}, {41, "Saria's house"},
    {42, "Carpenters' house"}, {52, "Link's house"}, {54, "Lon Lon stables"}, {55, "Impa's house"},
    {56, "Lakeside laboratory"}, {67, "Temple of Time"}, {76, "Talon's house"}, {80, "House of Skulltula"},
    {81, "Hyrule Field"}, {82, "Kakariko Village"}, {83, "Graveyard"}, {84, "Zora's River"}, {85, "Kokiri Forest"},
    {86, "Sacred Forest Meadow"}, {87, "Lake Hylia"}, {88, "Zora's Domain"}, {89, "Zora's Fountain"},
    {90, "Gerudo Valley"}, {91, "Lost Woods"}, {92, "Desert Colossus"}, {93, "Gerudo's Fortress"},
    {94, "Haunted Wasteland"}, {95, "Hyrule Castle"}, {96, "Death Mountain Trail"}, {97, "Death Mountain Crater"},
    {98, "Goron City"}, {99, "Lon Lon Ranch"}, {100, "Outside Ganon's Castle"}
};
constexpr const char* Area(unsigned scene) {
    for (const auto& area : AreaNames) if (area.Scene == scene) return area.Name;
    return "Unknown area";
}

// What the search takes for granted. Update with the model.
constexpr const char* Assumptions[] = {
    "A seed has to pass two searches. The steps and the victory list come from the first, which knows areas only as milestones.",
    "The proof, the spheres and the playthrough come from the second. It follows the rules of OoT Randomizer 9.1 for every room, age, time of day and water level.",
    "Each step and each sphere is one pass of its search. Several areas and events can open within the same one.",
    "Small keys stay in their own dungeon. The proof uses a locked door only if Link has to open it sooner or later, however he spends his keys.",
    "In the steps, dungeon supplies, maps and compasses count once the dungeon is cleared. The proof looks at the chest itself.",
    "No glitch or trick is ever asked for.",
    "Story rewards, songs, trades and shops are in their original places and cannot be missed.",
    "Link wins every fight, solves every puzzle and can renew rupees, ammunition, magic and bottle contents.",
    "An adult start returns to childhood first. Items found before that return are not used to open the route.",
    "Waiting in Hyrule Field passes the time. Savewarps are the original ones.",
    "Owned songs and spells never close a route. Using a warp song early is not tested.",
    "Enemy shuffle is not part of the search."
};

enum class Reason : uint8_t {
    None, Seed, Options, Settings, StartingItems, Exclusions, NothingShuffled, Opening, Placement,
    Unassigned, ItemBalance, Excluded, BadReturn, EarlySpheres, NoStart, LockedTool, NoEnding, Unreached, NoInterior, Unproven
};
constexpr const char* ReasonNames[] = {
    "none", "seed", "options", "settings", "starting-items", "exclusions", "nothing-shuffled", "opening", "placement",
    "unassigned", "item-balance", "excluded-progression", "bad-return", "early-spheres", "no-start", "locked-tool",
    "no-ending", "unreached-check", "no-interior", "not-proved"
};
static_assert(std::size(ReasonNames) == unsigned(Reason::Unproven) + 1);
struct Verdict {
    Reason Why = Reason::None;
    std::string Detail;
    explicit operator bool() const { return Why == Reason::None; }
};

#if defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
inline std::string Text(const char* format, ...) {
    char line[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    return line;
}
inline const char* NameOf(const Layout& world, unsigned i) {
    const auto* entry = FindLocation(world.Mq, world[i]);
    return entry ? entry->Name : "Unregistered chest";
}

// Judge a given placement and door plan. A layout with random starting grants
// must already be resolved. Follows Reachable, then Explore.
inline Verdict Diagnose(Layout world, uint32_t seed, const Rewards& items, const World& route) {
    for (unsigned i = 0; i < items.size(); ++i) {
        if (i < world.Size() && !items[i]) return {Reason::Unassigned, std::string(NameOf(world, i)) + " holds nothing."};
        if (i >= world.Size() && items[i]) return {Reason::Unassigned, Text("Entry %u has a reward but no chest.", i)};
    }
    for (unsigned i = 0; i < world.MainSize(); ++i)
        if ((world.Excluded & (1U << i)) && Ability(items[i]) && !GrantedAtStart(world.Extras, items[i]))
            return {Reason::Excluded, std::string(NameOf(world, i)) + " is excluded but holds the " + Item(items[i]) + "."};
    std::array<int, 256> early{}, supply{};
    for (unsigned i = 0; i < world.Size(); ++i) {
        const bool guide = i >= world.GuideStart() && i < world.SupplyStart();
        auto& counts = i >= world.SupplyStart() ? supply : early;
        const auto native = world[i].Item();
        ++counts[guide ? GuideReward(world.Starter, native) : native];
        --counts[items[i]];
    }
    for (const auto* counts : {&early, &supply})
        for (unsigned id = 0; id < counts->size(); ++id)
            if ((*counts)[id]) return {Reason::ItemBalance, Text("%s: %d %s than the chests started with.", Item(uint8_t(id)),
                                       std::abs((*counts)[id]), (*counts)[id] > 0 ? "fewer" : "more")};
    for (unsigned i = 0; i < AllInteriors.size(); ++i) {
        const unsigned room = route.houses.Inside[i];
        if (room < AllInteriors.size() && route.houses.Outside(room) == i) continue;
        return {Reason::BadReturn, Text("Entrance %04X in %s does not get its own way back.",
                                        AllInteriors[i].Route.In, Area(AllInteriors[i].OutsideScene))};
    }
    const auto result = Progression::Explore(world, seed, items, route);
    if (!result.rounds) return {Reason::NoStart, std::string("No safe start or return in ") + Area(StartPoint(seed, world.Pool).scene) + "."};
    if (result.Complete(world)) {
        // The placement rule also keeps child tools in early dungeon order.
        if (!Reachable(world, items)) return {Reason::EarlySpheres, "The placement breaks the fixed early dungeon order."};
        return {};
    }
    // A missing tool explains everything behind it. Lend it and see whether its
    // own chest opens. That separates a tool behind itself from an earlier block.
    std::string waiting;
    for (unsigned bit = 0; bit < std::size(Tools); ++bit) {
        if (result.tools & (1U << bit)) continue;
        unsigned at = 0;
        while (at < world.Size() && items[at] != Tools[bit]) ++at;
        if (at == world.Size()) continue;
        constexpr Starting::Field fields[] = {Starting::Sword, Starting::Sling, Starting::Bombs, Starting::Boom,
                                              Starting::Bow, Starting::Hammer, Starting::Lens, Starting::Boots};
        auto lent = world;
        lent.Extras = fields[bit].Set(lent.Extras, 1);
        if (Progression::Explore(lent, seed, items, route).sphere[at])
            return {Reason::LockedTool, std::string("The ") + Item(Tools[bit]) + " is in " + NameOf(world, at) +
                                        ", which needs the " + Item(Tools[bit]) + "."};
        if (waiting.empty()) waiting = std::string(" The ") + Item(Tools[bit]) + " in " + NameOf(world, at) + " is out of reach.";
    }
    for (unsigned i = 0; i < Progression::EventCount; ++i)
        if (!result.Has(Progression::Event(i)))
            return {Reason::NoEnding, std::string("The ending is out of reach. First missing step: ") + EventNames[i] + "." + waiting};
    for (unsigned i = 0; i < world.Size(); ++i)
        if (!result.sphere[i]) return {Reason::Unreached, std::string(NameOf(world, i)) + " is never reached."};
    for (unsigned age = 0; age < 2; ++age)
        for (const auto& door : AllInteriors) {
            const auto reach = result.access[age][door.Route.Scene];
            if (reach != Progression::Both)
                return {Reason::NoInterior, std::string(age ? "Adult" : "Child") + " Link cannot enter " + Area(door.Route.Scene) +
                                            (reach ? (reach == Progression::Day ? " at night." : " by day.") : ".")};
        }
    return {Reason::NoEnding, "The search stopped without the " + std::string(Item(Tools[0])) + " or another tool." + waiting};
}

// What the proof found for one placement, with the layout already resolved.
struct Proof {
    Logic::World World;
    uint32_t Doors;
    Logic::Search Found;
    Proof(const Layout& layout, uint32_t seed, const Rewards& items)
        : World(Logic::BuildWorld(layout, seed, items)), Doors(Logic::CertainDoors(World)), Found(World, Doors) {}
    Proof(const Proof&) = delete;

    unsigned Sphere(const Layout& layout, unsigned i) const {
        const auto* entry = FindLocation(layout.Mq, layout[i]);
        const unsigned place = entry ? World.Check(entry->Id()) : Logic::MaxPlaces;
        return place < Logic::MaxPlaces ? Found.Sphere[place] : 0;
    }
};
inline Verdict Judge(const Layout& layout, const Proof& proof, const Rewards& items) {
    if (Logic::Complete(layout, proof.World, proof.Found)) return {};
    for (bool tool : {true, false})
        for (unsigned i = 0; i < layout.Size(); ++i)
            if (!proof.Sphere(layout, i) && (!tool || (Ability(items[i]) && !GrantedAtStart(layout.Extras, items[i]))))
                return {Reason::Unproven, std::string("No sure way to ") + NameOf(layout, i) + ", which holds the " + Item(items[i]) + "."};
    return {Reason::Unproven, "No sure way to the ending."};
}

using Spoiler::Playthrough;

// Why no order of the early chests works. A shuffled child tool has to come
// before the dungeon which needs it, in a chest which is open to it.
inline std::string PlacementProblem(const Layout& world) {
    struct Gate { unsigned Scene; unsigned Tools; };
    constexpr Gate gates[] = {{Progression::Tree, 1 | 2}, {Progression::Cavern, 1 | 2 | 4}, {Progression::Jabu, 1 | 2 | 4 | 8}};
    for (const auto& gate : gates) {
        unsigned open = 0, needed = 0;
        std::string names;
        for (unsigned i = 0; i < world.MainSize(); ++i) {
            const auto chest = world[i];
            if (!(Group(chest.Item()) & world.Pool)) continue;
            const bool before = chest.Scene == Progression::Kokiri || chest.Scene == Progression::Mido || chest.Scene < gate.Scene;
            open += before && !(world.Excluded & (1U << i));
            if (!(Ability(chest.Item()) & gate.Tools) || GrantedAtStart(world.Extras, chest.Item())) continue;
            ++needed;
            names += std::string(names.empty() ? "" : ", ") + Item(chest.Item());
        }
        if (needed > open)
            return Text("Needed before %s: %s. The pool has %u such tools but only %u open chests before it.",
                        Area(gate.Scene), names.c_str(), needed, open);
    }
    Rewards native{};
    for (unsigned i = 0; i < world.Size(); ++i) native[i] = world[i].Item();
    auto early = world;
    early.Pool &= ~AllGuides & ~DungeonGear & ~ExtraChests;
    for (unsigned i = early.Size(); i < native.size(); ++i) native[i] = 0;
    early.Starter &= ~GuideMask;
    if (Reachable(early, native)) return "Only the original arrangement of the early chests can be played, so nothing would change.";
    return "No playable order of the early chests was found in 1,024 attempts.";
}

// Judge rules and a seed as the menu does, with the first rule that refuses them.
inline Verdict Diagnose(Layout world, uint32_t seed) {
    if (!seed || seed > MaxSeed) return {Reason::Seed, Text("Seeds run from 1 to %u.", MaxSeed)};
    if (!Starting::Valid(world.Extras)) return {Reason::Settings, "The starting equipment flags are not valid."};
    if (!ValidOptions(world.Pool)) return {Reason::Options, "These rules are unknown or contradict each other."};
    if (!ResolveStarting(world, seed)) return {Reason::StartingItems, "More random starting items than the pool can give."};
    if (!ValidSettings(world.Pool, world.Starter)) return {Reason::Settings, "The starting or map rules contradict the pool."};
    if (world.Excluded & ~Excludable(world)) return {Reason::Exclusions, "An excluded location is not in the pool."};
    if (!Settings::Valid(world.Rules)) return {Reason::Settings, "These settings are unknown or contradict each other."};
    if (!world.Pool && !world.Starter && !world.Extras && world.Rules.Empty()) return {Reason::NothingShuffled, "No option is on."};
    if ((world.Pool & (AgeMask | TravelRules | ForestStart)) &&
        !SafeOpening(seed, world.Pool, PlanDoors(seed, world.Pool), PlanMixed(seed, world.Pool)))
        return {Reason::Opening, std::string("The start in ") + Area(StartPoint(seed, world.Pool).scene) + " is not safe."};
    Rewards items{};
    if (!Generate(world, seed, items)) {
        unsigned active = 0;
        for (unsigned i = 0; i < world.MainSize(); ++i) active += (Group(world[i].Item()) & world.Pool) != 0;
        if (active < 2) return {Reason::NothingShuffled, "Fewer than two chests to exchange and no other option on."};
        return {Reason::Placement, PlacementProblem(world)};
    }
    // The milestone search only knows the unmodified world.
    if (world.Rules.Empty())
        if (const auto verdict = Diagnose(world, seed, items, Progression::BuildWorld(world, seed)); !verdict) return verdict;
    return Judge(world, {world, seed, items}, items);
}

// One sufficient set of rewards and story steps which still reaches the ending.
// Removes the latest first. Another set may work as well.
struct Victory {
    std::vector<unsigned> Checks;
    uint64_t Events = 0;
    Result Route;
};
inline Victory Trace(const Layout& world, uint32_t seed, Rewards items, World route) {
    Victory v{{}, 0, Progression::Explore(world, seed, items, route)};
    if (!v.Route.Has(Progression::Ending)) return v;
    const auto first = v.Route;
    const auto wins = [&] { return Progression::Explore(world, seed, items, route).Has(Progression::Ending); };
    for (unsigned step = first.rounds; step; --step) {
        for (unsigned i = 0; i < world.Size(); ++i) {
            if (first.sphere[i] != step || !Ability(items[i])) continue;
            const auto item = items[i];
            items[i] = 0;
            if (!wins()) items[i] = item;
        }
        for (unsigned e = 0; e < Progression::Ending; ++e) {
            const auto flag = Progression::Flag(Progression::Event(e));
            if (first.when[e] != step || (route.unavailable & flag)) continue;
            route.unavailable |= flag;
            if (!wins()) route.unavailable &= ~flag;
        }
    }
    v.Route = Progression::Explore(world, seed, items, route);
    v.Events = v.Route.events;
    for (unsigned i = 0; i < world.Size(); ++i)
        if (v.Route.sphere[i] && Ability(items[i]) && !GrantedAtStart(world.Extras, items[i])) v.Checks.push_back(i);
    return v;
}

inline const char* PoolName(const Layout& world, unsigned i) {
    return i < world.MainSize() ? "early" : i < world.GuideStart() ? "gear" : i < world.SupplyStart() ? "guide" : "supply";
}
inline bool Shuffled(const Layout& world, unsigned i) {
    return i >= world.SupplyStart() || (Group(world[i].Item()) & world.Pool);
}
// What the game's own chest gives after the room hook.
inline uint8_t Awarded(const Layout& world, const Rewards& items, unsigned i) {
    return uint8_t((Replace(world, items, world[i]) >> 5) & 127);
}

// JSON with one check, door or step to a line, so two reports compare with diff.
// A full item pool is arranged again from its seed, unless a stored game brings its own.
inline Verdict Arrange(const Layout& rules, uint32_t seed, Placement& items, bool stored) {
    if (stored || Logic::Arrange(rules, seed, items)) return {};
    return {Reason::Placement, "No arrangement of the item pool keeps these rules with this seed."};
}
inline std::string Write(const Layout& rules, uint32_t seed, const Placement* stored = nullptr) {
    const bool full = rules.Rules.Full();
    Placement arranged;
    if (stored) arranged = *stored;
    const auto verdict = full ? Arrange(rules, seed, arranged, stored) : Diagnose(rules, seed);
    std::string out = "{\n  \"report\": 2,\n  \"spoilers\": true,\n";
    const auto quote = [](const std::string& text) {
        std::string result = "\"";
        for (char c : text) { if (c == '"' || c == '\\') result += '\\'; result += c; }
        return result + '"';
    };
    const auto list = [&](const char* key, const std::vector<std::string>& rows, bool last = false) {
        out += Text("  \"%s\": [", key);
        for (std::size_t i = 0; i < rows.size(); ++i) out += (i ? ",\n    " : "\n    ") + rows[i];
        out += rows.empty() ? "]" : "\n  ]";
        out += last ? "\n" : ",\n";
    };
    const auto join = [&](const std::vector<std::string>& names) {
        std::string result = "[";
        for (const auto& name : names) result += (result.size() > 1 ? ", " : "") + quote(name);
        return result + "]";
    };
    auto world = rules;
    const bool resolved = Starting::Valid(rules.Extras) && ResolveStarting(world, seed);
    const bool readable = resolved && ValidOptions(rules.Pool) && ValidSettings(rules.Pool, rules.Starter);
    out += Text("  \"seed\": %u,\n  \"layout\": \"%s\",\n  \"seedVersion\": \"%s\",\n  \"code\": \"%s\",\n",
                seed, rules.Mq ? "Master Quest" : "Normal", RecordFormat(rules), ShareCode(rules, seed).c_str());
    const auto flags = [&](const char* key, const Layout& l) {
        out += Text("  \"%s\": {\"pool\": \"0x%08x\", \"excluded\": \"0x%04x\", \"starter\": \"0x%08x\", \"extras\": \"0x%013llx\"},\n",
                    key, l.Pool, l.Excluded, l.Starter, static_cast<unsigned long long>(l.Extras));
    };
    flags("settings", rules);
    flags("resolved", world);
    struct Option { unsigned Bit; const char* Name; };
    constexpr Option options[] = {
        {1, "Kokiri Sword"}, {2, "Slingshot"}, {4, "Bomb Bag"}, {8, "Boomerang"}, {16, "Hearts"}, {32, "Shields"}, {64, "Rupees"},
        {ShuffleGuides, "Child dungeon maps"}, {TempleGuides, "Temple maps"}, {SideGuides, "Side dungeon maps"},
        {ForestDoors, "Kokiri doors"}, {MoveHome, "Link's house"}, {VillageDoors, "Kakariko doors"}, {RanchDoors, "Ranch doors"},
        {DungeonGear, "Dungeon gear"}, {SkipIntro, "Skip opening"}, {StartRupees, "Start with 50 rupees"},
        {StartShield, "Start with Deku Shield"}, {ExtraChests, "Supplies"}, {ForestStart, "Forest start"},
        {MixedDoors, "Mixed doors"}, {CrossDoors, "Mixed doors with Kokiri"}, {RegionalStart, "Regional adult start"}
    };
    std::vector<std::string> on;
    for (const auto& option : options) if (world.Pool & option.Bit) on.push_back(option.Name);
    out += "  \"options\": " + join(on) + ",\n";
    if (readable) {
        out += Text("  \"rules\": {\"startingAge\": \"%s\", \"enemyShuffle\": \"%s\", \"maps\": \"%s\", \"compasses\": \"%s\", "
                    "\"damageMultiplier\": \"%s\", \"heroMode\": %s, \"startingHearts\": %u, \"maxRupees\": %s},\n",
                    AgeLabel(rules.Pool), EnemyLabel(rules.Pool), GuideLabels[Policy(rules.Starter, MapShift)],
                    GuideLabels[Policy(rules.Starter, CompassShift)], Starting::DamageLabels[Starting::DamageIndex(rules.Extras)],
                    rules.Extras & Starting::HeroMode ? "true" : "false", Starting::HeartCount(world.Extras),
                    world.Starter & MaxRupees ? "true" : "false");
        const auto start = StartPoint(seed, world.Pool);
        out += Text("  \"start\": {\"age\": \"%s\", \"entrance\": \"%04X\", \"scene\": %u, \"area\": %s, \"time\": \"%s\"},\n",
                    StartsAdult(seed, world.Pool) ? "Adult" : "Child", start.entrance, start.scene, quote(Area(start.scene)).c_str(),
                    OpeningTime(seed, world.Pool).label);
    }
    if (!rules.Rules.Empty()) {
        std::vector<std::string> chosen;
        for (unsigned i = 0; i < Settings::FieldCount; ++i) {
            const auto field = Settings::Field(i);
            const auto& row = Settings::Rows[i];
            std::string value = quote(Settings::Shown(rules.Rules, field));
            if (row.List()) {
                std::vector<std::string> names;
                for (unsigned k = 0; k < row.Count; ++k) if (rules.Rules.Has(field, k)) names.push_back(row.Choices[k]);
                value = join(names);
            }
            chosen.push_back(Text("{\"id\": \"%s\", \"name\": %s, \"value\": ", row.Id, quote(row.Label).c_str()) + value + "}");
        }
        list("chosen", chosen);
        std::vector<std::string> ways;
        const unsigned open = Settings::ShortcutMask(rules.Rules, seed, rules.Mq);
        for (unsigned i = 0; i < std::size(Settings::ShortcutDungeons); ++i)
            if (open & (1U << i)) ways.push_back(Settings::ShortcutDungeons[i]);
        out += "  \"shortcuts\": " + join(ways) + ",\n";
    }
    // What new games accept. A file which already exists plays on either way.
    out += Text("  \"valid\": %s,\n  \"failure\": {\"reason\": \"%s\", \"detail\": %s},\n", verdict ? "true" : "false",
                ReasonNames[unsigned(verdict.Why)], quote(verdict.Detail).c_str());
    Rewards items{};
    if (full && readable && verdict) {
        uint16_t completed = 0;
        const auto game = Logic::Restore(rules, seed, arranged, &completed, nullptr);
        const Logic::Search found(game);
        unsigned sure = 0;
        std::vector<std::string> rows;
        // What the ending takes, as the game counts it
        constexpr const char* needs[] = {"nothing", "as in the game", "stones", "medallions", "dungeon rewards", "Gold Skulltula Tokens",
                                         "hearts", "Triforce Pieces", "its own place", "an item"};
        const auto goals = Settings::GoalsOf(rules.Rules, seed);
        const auto goal = [&](const Settings::Goal& g) {
            return quote(g.Count ? std::to_string(g.Count) + " " + needs[unsigned(g.What)] : std::string(needs[unsigned(g.What)]));
        };
        std::vector<std::string> trials, done;
        for (unsigned i = 0; i < std::size(Settings::TrialNames); ++i) if (goals.Trials & (1U << i)) trials.push_back(Settings::TrialNames[i]);
        for (unsigned i = 0; i < std::size(Settings::ShortcutDungeons); ++i) if (completed & (1U << i)) done.push_back(Settings::ShortcutDungeons[i]);
        out += "  \"goals\": {\"bridge\": " + goal(goals.Bridge) + ", \"ganonBossKey\": " + goal(goals.Key) + ", \"trials\": " + join(trials) +
               ", \"completed\": " + join(done) + "},\n";
        const auto prices = Logic::DealsOf(rules.Rules, seed);
        for (const auto& entry : arranged.Entries) {
            const auto place = Logic::PlaceCoded(*game.Rules, entry.Place);
            const auto vanilla = game.Rules->Places[place].Holds;
            sure += found.Has(place);
            const int slot = game.Rules->Places[place].Kind == Logic::ShopPlace ? Logic::ShopSlot(game.Rules->Places[place].Check) : -1;
            const auto* ware = slot >= 0 ? Logic::WareOf(game.Holds[place]) : nullptr;
            const std::string price = slot < 0 ? std::string() : Text(", \"price\": %d", ware ? int(ware->Price) : int(prices[unsigned(slot)]));
            rows.push_back(Text("{\"code\": \"%04X\", \"name\": %s, \"vanilla\": %s, \"item\": %s, \"excluded\": %s, \"sphere\": %u%s}",
                                unsigned(entry.Place), quote(game.Name(place)).c_str(),
                                quote(vanilla ? Logic::Names[Logic::ItemNames[vanilla]] : "Nothing").c_str(),
                                quote(Logic::Names[Logic::ItemNames[game.Holds[place]]]).c_str(),
                                rules.Shut.Has(entry.Place) ? "true" : "false", unsigned(found.Sphere[place]),
                                price.c_str()));
        }
        out += Text("  \"proof\": {\"ending\": %s, \"checks\": %u, \"of\": %u, \"spheres\": %u},\n",
                    found.Won() ? "true" : "false", sure, unsigned(arranged.Entries.size()), unsigned(found.Spheres));
        list("places", rows);
        rows.clear();
        for (const auto& turn : arranged.Turns) {
            const auto &way = Ways[turn.Way], &as = Ways[turn.As];
            rows.push_back(Text("{\"from\": %s, \"vanilla\": %s, \"to\": %s, \"arrivesFrom\": %s}", quote(way.From).c_str(), quote(way.To).c_str(),
                                quote(as.To).c_str(), quote(as.From).c_str()));
        }
        list("entrances", rows);
        rows.clear();
        for (const auto& stop : Playthrough(game, found, 0))
            rows.push_back(Text("{\"sphere\": %u, \"item\": %s, \"at\": %s}", stop.Sphere, quote(stop.Item).c_str(),
                                quote(game.Name(stop.Place)).c_str()));
        list("playthrough", rows);
    }
    const bool placed = !full && readable && Generate(rules, seed, items);
    if (placed) {
        const auto route = Progression::BuildWorld(world, seed);
        const auto result = Progression::Explore(world, seed, items, route);
        const Proof proof(world, seed, items);
        unsigned sure = 0;
        for (unsigned i = 0; i < world.Size(); ++i) sure += proof.Sphere(world, i) != 0;
        out += Text("  \"proof\": {\"ending\": %s, \"checks\": %u, \"of\": %u, \"spheres\": %u},\n",
                    proof.Found.Won() ? "true" : "false", sure, world.Size(), proof.Found.Spheres);
        std::vector<std::string> rows;
        for (unsigned i = 0; i < world.Size(); ++i) {
            const auto* entry = FindLocation(world.Mq, world[i]);
            const bool excluded = i < world.MainSize() && (world.Excluded & (1U << i));
            const auto award = Awarded(world, items, i);
            rows.push_back(Text("{\"id\": \"%08X\", \"name\": %s, \"scene\": %u, \"flag\": %u, \"pool\": \"%s\", \"shuffled\": %s, "
                                "\"excluded\": %s, \"vanilla\": \"%s\", \"assigned\": \"%s\", \"awarded\": \"%s\", \"substituted\": %s, \"step\": %u, \"sphere\": %u}",
                                entry->Id(), quote(entry->Name).c_str(), unsigned(entry->Scene), unsigned(entry->Flag), PoolName(world, i),
                                Shuffled(world, i) ? "true" : "false", excluded ? "true" : "false", Item(world[i].Item()), Item(items[i]),
                                Item(award), award != items[i] ? "true" : "false", unsigned(result.sphere[i]), proof.Sphere(world, i)));
        }
        list("locations", rows);
        rows.clear();
        for (unsigned i = 0; i < AllInteriors.size(); ++i) {
            const auto& door = AllInteriors[i];
            const auto& room = AllInteriors[route.houses.Inside[i]];
            rows.push_back(Text("{\"from\": %s, \"exit\": %u, \"vanilla\": \"%04X\", \"entrance\": \"%04X\", \"to\": %s}",
                                quote(Area(door.OutsideScene)).c_str(), door.Route.Index, door.Route.In, room.Route.In,
                                quote(Area(room.Route.Scene)).c_str()));
        }
        list("entrances", rows);
        rows.clear();
        for (unsigned i = 0; i < AllInteriors.size(); ++i) {
            const auto& room = AllInteriors[i];
            const auto& back = AllInteriors[route.houses.Outside(i)];
            rows.push_back(Text("{\"from\": %s, \"vanilla\": \"%04X\", \"entrance\": \"%04X\", \"to\": %s}", quote(Area(room.Route.Scene)).c_str(),
                                room.Route.Out, back.Route.Out, quote(Area(back.OutsideScene)).c_str()));
        }
        list("returns", rows);
        if (rules.Rules.Empty()) {
        const auto tool = [](unsigned bit) { return std::string(Item(Tools[bit])); };
        rows.clear();
        for (unsigned step = 0; step <= result.rounds; ++step) {
            std::vector<std::string> areas, events, checks, tools;
            for (unsigned age = 0; age < 2; ++age)
                for (unsigned area = 0; area < Progression::AreaCount; ++area)
                    for (unsigned time = 0; time < 2; ++time)
                        if ((result.access[age][area] & (1U << time)) && result.accessWhen[age][area][time] == step)
                            areas.push_back(Text("%s, %s, %s", Area(area), age ? "adult" : "child", time ? "night" : "day"));
            for (unsigned e = 0; e < Progression::EventCount; ++e)
                if (result.Has(Progression::Event(e)) && result.when[e] == step) events.push_back(EventNames[e]);
            for (unsigned bit = 0; bit < std::size(Tools); ++bit)
                if ((result.tools & (1U << bit)) && result.toolWhen[bit] == step) tools.push_back(tool(bit));
            for (unsigned i = 0; i < world.Size(); ++i)
                if (step && result.sphere[i] == step) checks.push_back(NameOf(world, i));
            rows.push_back(Text("{\"step\": %u, \"areas\": ", step) + join(areas) + ", \"events\": " + join(events) +
                           ", \"checks\": " + join(checks) + ", \"tools\": " + join(tools) + "}");
        }
        list("steps", rows);
        rows.clear();
        const auto win = Trace(world, seed, items, route);
        for (unsigned step = 1; step <= win.Route.rounds && win.Route.Has(Progression::Ending); ++step) {
            std::array<bool, std::size(Tools)> found{};
            for (unsigned i : win.Checks)
                if (win.Route.sphere[i] == step) {
                    rows.push_back(Text("{\"step\": %u, \"item\": \"%s\", \"at\": %s}", step, Item(items[i]), quote(NameOf(world, i)).c_str()));
                    for (unsigned bit = 0; bit < found.size(); ++bit) found[bit] |= Tools[bit] == items[i];
                }
            for (unsigned bit = 4; bit < found.size(); ++bit)
                if (!(world.Pool & DungeonGear) && win.Route.toolWhen[bit] == step && !found[bit])
                    rows.push_back(Text("{\"step\": %u, \"item\": \"%s\", \"at\": %s}", step, Item(Tools[bit]),
                                        quote(FindLocation(world.Mq, Gear[world.Mq][bit - 4])->Name).c_str()));
            for (unsigned e = 0; e < Progression::EventCount; ++e)
                if (win.Route.Has(Progression::Event(e)) && win.Route.when[e] == step)
                    rows.push_back(Text("{\"step\": %u, \"event\": %s}", step, quote(EventNames[e]).c_str()));
        }
        list("victory", rows);
        }
        rows.clear();
        for (const auto& stop : Playthrough(proof.World, proof.Found, proof.Doors))
            if (std::strncmp(stop.Item, "Silver Rupee", 12)) rows.push_back(
                Text("{\"sphere\": %u, \"item\": %s, \"at\": %s}", stop.Sphere, quote(stop.Item).c_str(),
                     quote(proof.World.Name(stop.Place)).c_str()));
        list("playthrough", rows);
    }
    std::vector<std::string> notes;
    for (const auto* note : Assumptions) notes.push_back(quote(note));
    list("assumptions", notes, true);
    return out + "}\n";
}

} // namespace Oot3dA32Window::Randomizer::Report
