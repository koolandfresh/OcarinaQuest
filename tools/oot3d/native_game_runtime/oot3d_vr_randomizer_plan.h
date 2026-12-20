// The full item pool of a new game: what its settings shuffle and where each item
// goes. The result is kept with the game's record and never made again, so nothing
// here can change a game which exists. A share code holds only the rules and the
// seed. Whatever would give another result for those needs a new choice of
// Settings::Generation.
#pragma once
#include "oot3d_vr_randomizer_entrances.h"
#include "oot3d_vr_randomizer_proof.h"

#include <string>
#include <string_view>

namespace Oot3dA32Window::Randomizer {

// Each shuffled location with its item, both by the reference's own numbers.
struct Placement {
    struct Entry {
        uint16_t Place, Item;
        constexpr bool operator==(const Entry&) const = default;
    };
    std::vector<Entry> Entries;     // In the order of the places
    Logic::Detours Turns;           // Shuffled ways which lead elsewhere

    bool Empty() const { return Entries.empty(); }
    const Entry* Find(unsigned place) const {
        const auto at = std::lower_bound(Entries.begin(), Entries.end(), place,
                                         [](const Entry& e, unsigned code) { return e.Place < code; });
        return at != Entries.end() && at->Place == place ? &*at : nullptr;
    }
    bool operator==(const Placement&) const = default;
};
inline std::string Text(const Placement& items) {
    std::string text;
    for (const auto& e : items.Entries) text += Settings::Hex4(e.Place) + Settings::Hex4(e.Item);
    if (!items.Turns.empty()) text += ':';
    for (const auto& t : items.Turns) text += Settings::Hex4(t.Way) + Settings::Hex4(t.As);
    return text;
}

namespace Logic {

// The item and the place with one of the reference's numbers, or 0 and MaxPlaces.
inline uint16_t ItemCoded(unsigned code) {
    for (unsigned i = 1; i < Item::Count_; ++i) if (Items[i].Code == code) return uint16_t(i);
    return Item::None;
}
inline unsigned PlaceCoded(const Map& map, unsigned code) {
    for (unsigned i = 0; i < map.PlaceCount; ++i) if (map.Places[i].Code == code && map.Places[i].Check > 1) return i;
    return MaxPlaces;
}
// What a game has put at one of the registry's locations
inline const Placement::Entry* EntryOf(bool mq, const Placement& items, const Location* check) {
    const auto& map = mq ? MqMap : NormalMap;
    for (unsigned i = 0; check && i < map.PlaceCount; ++i)
        if (map.Places[i].Check == check->Id()) return items.Find(map.Places[i].Code);
    return nullptr;
}
inline const char* NameOf(uint16_t item) { return Names[ItemNames[item]]; }

// Filler::Ringed's bits for the entries of Settings::RingPlaces
inline uint16_t RingBits(unsigned chosen) {
    uint16_t bits = 0;
    for (unsigned i = 0; i < std::size(Randomizer::Settings::RingPlaces); ++i) {
        if (!(chosen & (1U << i))) continue;
        const unsigned area = AreaNamed(Randomizer::Settings::RingPlaces[i]);
        bits |= uint16_t(1U << (i == 0 ? 12 : i == 1 ? 13 : area - FirstDungeon));
    }
    return bits;
}

// Small keys which can be outside of their own dungeon, or which Link never needs
constexpr bool FarKeys(const Randomizer::Settings::Values& rules) {
    const unsigned choice = rules[Randomizer::Settings::SmallKeys];
    const auto range = choice ? Range(choice + 1) : Range::Remove;
    return range != Range::Vanilla && range != Range::Own;
}

// The puzzles whose silver rupees come as one pouch, as bits of SilverItems
inline uint32_t PouchesOf(const Randomizer::Settings::Values& rules, uint32_t seed, bool mq) {
    namespace O = Randomizer::Settings;
    uint32_t bits = 0, here = 0;
    std::vector<unsigned> puzzles;
    for (unsigned i = 0; i < std::size(SilverItems); ++i)
        if (SilversIn(mq ? MqMap : NormalMap, i)) here |= 1U << i, puzzles.push_back(i);
    if (rules[O::PouchMode] == O::PouchesAll) bits = here;
    else if (rules[O::PouchMode] == O::PouchesChosen) bits = rules.Mask(O::Pouches) & here;
    else if (rules[O::PouchMode] == O::PouchesRandom) {
        Dice dice{uint64_t(seed) << 8 | 0x53};
        for (unsigned left = dice.Below(unsigned(puzzles.size()) + 1); left; --left) {
            const unsigned at = dice.Below(unsigned(puzzles.size()));
            bits |= 1U << puzzles[at];
            puzzles.erase(puzzles.begin() + at);
        }
    }
    return bits;
}

// What the shops ask for their special deals, by ShopSlot, or -1 for their own goods.
// The four places on the right take them, in the reference's order.
inline std::array<int16_t, ShopPlaces> DealsOf(const Randomizer::Settings::Values& rules, uint32_t seed) {
    namespace O = Randomizer::Settings;
    std::array<int16_t, ShopPlaces> prices;
    prices.fill(-1);
    if (rules[O::Shops] <= O::ShopsMixed) return prices;
    Dice dice{uint64_t(seed) << 8 | 0x54};
    const unsigned least = rules.Amount(O::LeastPrice), steps = (rules.Amount(O::MostPrice) - least) / 5;
    for (unsigned shop = 0; shop < std::size(Shops); ++shop) {
        const unsigned count = rules[O::Shops] == O::ShopsRandom ? dice.Below(5) : rules[O::Shops] - O::ShopsMixed;
        constexpr unsigned order[] = {6, 4, 7, 5};
        for (unsigned i = 0; i < count; ++i) {
            const unsigned slot = shop * 8 + order[i];
            unsigned price = least;
            if (rules[O::Prices] == O::PricesNative) {
                for (unsigned p = 0; p < NormalMap.PlaceCount; ++p)
                    if (NormalMap.Places[p].Kind == ShopPlace && ShopSlot(NormalMap.Places[p].Check) == int(slot))
                        price = WareOf(NormalMap.Places[p].Holds)->Price;
            } else if (rules[O::Prices] == O::PricesUniform) price += 5 * dice.Below(steps + 1);
            else if (steps) {
                // As often as the square root of x times (1 - x), squared to stay whole
                for (;;) {
                    const uint64_t at = dice.Below(steps), roll = dice.Below(65536), n = steps;
                    const uint64_t rest = 2 * n - 2 * at - 1;
                    if (roll * roll * 32 * n * n * n >= (27ULL << 32) * (2 * at + 1) * rest * rest) continue;
                    price += unsigned(5 * at);
                    break;
                }
            }
            prices[slot] = int16_t(price);
        }
    }
    return prices;
}

// What these settings shuffle. Their choices are in the order of Range where one
// decides how far an item may go.
inline Shuffle ShuffleOf(const Layout& layout, uint32_t seed) {
    namespace O = Randomizer::Settings;
    const auto& rules = layout.Rules;
    Shuffle how;
    const auto guide = [&](O::Field f) { return Range(rules[f]); };
    const auto key = [&](O::Field f) { return rules[f] ? Range(rules[f] + 1) : Range::Remove; };
    how.Maps = guide(O::Maps);
    how.Compasses = guide(O::Compasses);
    how.Keys = key(O::SmallKeys);
    how.BossKeys = key(O::BossKeys);
    const auto goals = O::GoalsOf(rules, seed);
    if (rules[O::GanonKey] <= O::GanonAnywhere) how.GanonsKey = key(O::GanonKey);
    switch (goals.Key.What) {
    case O::Needs::Scene: how.Goal = GanonKey::Scene; break;
    case O::Needs::Stones: how.Goal = GanonKey::Stones; break;
    case O::Needs::Medallions: how.Goal = GanonKey::Medallions; break;
    case O::Needs::Rewards: how.Goal = GanonKey::Rewards; break;
    case O::Needs::Tokens: how.Goal = GanonKey::Tokens; break;
    case O::Needs::Hearts: how.Goal = GanonKey::Hearts; break;
    case O::Needs::Triforces: how.Goal = GanonKey::Triforce; break;
    default: break;
    }
    if (rules[O::TriforceHunt]) how.TriforcePieces = uint8_t(rules.Amount(O::TriforceCount));
    for (unsigned i = 0; i < std::size(O::ShortcutDungeons); ++i)
        if ((goals.Empty >> i) & 1) how.Empty |= uint16_t(1U << (AreaNamed(O::ShortcutDungeons[i]) - FirstDungeon));
    how.EmptyRewards = rules[O::EmptyMode] == O::EmptyByReward ? uint16_t(rules.Mask(O::EmptyRewards)) : uint16_t(0);
    constexpr Range hideout[] = {Range::Vanilla, Range::Fortress, Range::Regional, Range::Overworld, Range::AnyDungeon, Range::Anywhere},
                    rewards[] = {Range::Vanilla, Range::Bosses, Range::Own, Range::Regional, Range::Overworld, Range::AnyDungeon,
                                 Range::Anywhere};
    static_assert(std::size(hideout) == std::size(O::HideoutChoices) && std::size(rewards) == std::size(O::RewardChoices));
    how.HideoutKeys = hideout[rules[O::HideoutKeys]];
    how.Rewards = rewards[rules[O::ShuffleRewards]];
    how.Song = Songs(rules[O::ShuffleSongs]);
    how.Tokens = Part(rules[O::Tokensanity]);
    how.Size = PoolSize(rules[O::ItemPool]);
    how.Trap = Traps(rules[O::IceTraps]);
    how.TrapAmount = rules.Amount(how.Trap == Traps::Percent ? O::TrapPercent : O::TrapCount);
    how.Sword = rules[O::KokiriSword];
    how.Ocarinas = rules[O::Ocarinas];
    how.Card = rules[O::GerudoCard];
    how.Beans = rules[O::Beans];
    how.Merchants = rules[O::Merchants];
    how.Frogs = rules[O::FrogRupees];
    how.HundredTokens = rules[O::HundredTokens];
    constexpr Part things[] = {Part::None, Part::All, Part::Overworld, Part::Dungeons};
    constexpr Range games[] = {Range::Remove, Range::Vanilla, Range::Regional, Range::Overworld, Range::AnyDungeon, Range::Anywhere},
                    silver[] = {Range::Remove, Range::Vanilla, Range::Own, Range::Regional, Range::Overworld, Range::AnyDungeon,
                                Range::Anywhere};
    static_assert(std::size(things) == std::size(O::ThingChoices) && std::size(games) == std::size(O::GameKeyChoices) &&
                  std::size(silver) == std::size(O::SilverChoices) && std::size(SilverItems) == std::size(O::SilverPuzzles));
    how.Loose = things[rules[O::LooseItems]];
    how.Pots = things[rules[O::Pots]];
    how.EmptyPots = rules[O::EmptyPots];
    how.Crates = things[rules[O::Crates]];
    how.EmptyCrates = rules[O::EmptyCrates];
    how.Cows = rules[O::Cows];
    how.Hives = rules[O::Hives];
    how.Wonders = rules[O::Wonders];
    how.Scrubs = rules[O::Scrubs];
    how.Loach = rules[O::Loach];
    how.Notes = rules[O::Notes];
    how.Shops = rules[O::Shops] != O::ShopsOff;
    how.Deals = rules[O::Shops] > O::ShopsMixed;
    how.Prices = DealsOf(rules, seed);
    how.GameKeys = games[rules[O::GameKeys]];
    how.Silver = silver[rules[O::SilverRupees]];
    how.Pouches = PouchesOf(rules, seed, layout.Mq);
    how.ChildTrades = uint16_t(rules.Mask(O::ChildTrades));
    how.AdultTrades = rules[O::AdultTradeShuffle];
    how.AdultTrade = uint16_t(rules.Mask(O::AdultTrades));
    how.OneMajor = rules[O::OneMajor];
    how.BlueFireArrows = rules[O::BlueArrows];
    how.RauruForced = rules[O::RauruGift] == O::RauruForced;
    how.FortressHeart = rules[O::FortressHeart] == O::HeartShuffled && rules[O::HideoutDoors] && rules[O::Interiors];
    how.Guarantee = uint8_t(rules[O::Reachable]);
    constexpr unsigned rings = std::size(O::RingPlaces);
    unsigned chosen = rules[O::RingMode] == O::RingsAll ? (1U << rings) - 1 : rules.Mask(O::Rings);
    if (rules[O::RingMode] == O::RingsRandom) {
        Dice dice{uint64_t(seed) << 8 | 0x52};
        for (unsigned left = dice.Below(rings + 1); left;) {
            const unsigned bit = 1U << dice.Below(rings);
            if (chosen & bit) continue;
            chosen |= bit;
            --left;
        }
    }
    how.Rings = RingBits(chosen);
    how.RingsWithBossKey = rules[O::RingBossKey] != 0;
    return how;
}

// Which ways are shuffled
inline Doors DoorsOf(const Randomizer::Settings::Values& rules) {
    namespace O = Randomizer::Settings;
    Doors doors;
    if (!rules.Full()) return doors;
    doors.Interiors = uint8_t(rules[O::Interiors]);
    doors.Hideout = doors.Interiors && rules[O::HideoutDoors];
    doors.Grottos = rules[O::Grottos];
    doors.Dungeons = uint8_t(rules[O::DungeonDoors]);
    doors.Bosses = uint8_t(rules[O::BossDoors]);
    doors.Tower = doors.Bosses && rules[O::TowerDoor];
    doors.Overworld = rules[O::OverworldDoors];
    doors.River = rules[O::RiverExit];
    doors.Owls = rules[O::OwlDrops];
    doors.Songs = rules[O::WarpSongs];
    doors.ChildSpawn = rules.Mask(O::Spawns) & 1;
    doors.AdultSpawn = rules.Mask(O::Spawns) & 2;
    doors.ClosedForest = O::ForestOf(rules) == O::ForestClosed;
    return doors;
}

// The world before anything is shuffled, with what Link starts with.
inline World OpenWorld(const Layout& resolved, uint32_t seed) {
    World world(resolved.Mq);
    Equip(world, resolved);
    ApplyRules(world, resolved, seed);
    return world;
}

// The places which these settings shuffle, by their index in the map. The seed
// only decides the random ones among the settings.
inline std::vector<uint16_t> Shuffled(Layout layout, uint32_t seed = 1) {
    std::vector<uint16_t> places;
    if (!ResolveStarting(layout, seed)) return places;
    auto how = ShuffleOf(layout, seed);
    // Which places have the special deals is not known before the seed is.
    if (layout.Rules[Randomizer::Settings::Shops] == Randomizer::Settings::ShopsRandom)
        for (unsigned i = 0; i < ShopPlaces; ++i) how.Prices[i] = i % 8 >= 4 ? 0 : -1;
    Filler fill(OpenWorld(layout, seed), how, 1);
    (void)fill.Collect({});
    for (unsigned i = 0; i < fill.Game.Rules->PlaceCount; ++i) if (fill.IsOpen(i)) places.push_back(uint16_t(i));
    return places;
}

inline World Restore(Layout layout, uint32_t seed, const Placement& items, uint16_t* done = nullptr, std::vector<uint16_t>* free = nullptr);

// Keys, maps and compasses which the settings hand over at the start: how many of
// each, by item. With a game's items also the rewards of the dungeons which are done.
inline std::vector<std::pair<uint16_t, unsigned>> GivenAtStart(const Layout& layout, uint32_t seed, const Placement* items = nullptr) {
    std::vector<std::pair<uint16_t, unsigned>> given;
    if (!layout.Rules.Full()) return given;
    const auto how = ShuffleOf(layout, seed);
    const auto& map = layout.Mq ? MqMap : NormalMap;
    std::array<uint8_t, Item::Count_> count{};
    const auto free = [](Range r) { return r == Range::Remove || r == Range::StartWith; };
    for (unsigned i = 0; i < map.PlaceCount; ++i) {
        const auto item = map.Places[i].Holds;
        if (map.Places[i].Check <= 1 || !item) continue;
        const auto kind = Items[item].Kind;
        if ((kind == SmallKeyItem && free(how.Keys)) || (kind == BossKeyItem && free(how.RingHolds(item) ? how.Keys : how.BossKeys)) ||
            (kind == GanonKeyItem && how.Goal == GanonKey::Placed && free(how.GanonsKey)) || (kind == MapItem && how.Maps == Range::StartWith) ||
            (kind == CompassItem && how.Compasses == Range::StartWith)) ++count[item];
    }
    // The Shadow Temple's shortcut brings two of its keys while they are in place.
    if (how.Keys == Range::Vanilla)
        count[Item::Small_Key_Spirit_Temple] = layout.Mq ? 3 : 0,
        count[Item::Small_Key_Shadow_Temple] = uint8_t(Randomizer::Settings::ShadowKeys(
            Randomizer::Settings::ShortcutMask(layout.Rules, seed, layout.Mq)));
    if (items && (how.Empty || how.EmptyRewards)) {
        const auto world = Restore(layout, seed, *items);
        for (auto item : RewardList) count[item] = uint8_t(world.Start[item]);
    }
    // Rauru's own gift. Any other one is handed over as a check.
    if (layout.Rules[Randomizer::Settings::RauruGift] && how.Rewards == Range::Vanilla) count[Item::Light_Medallion] = 1;
    for (unsigned i = 1; i < count.size(); ++i) if (count[i]) given.push_back({uint16_t(i), count[i]});
    return given;
}

// Shuffled ways do not fit at the first throw as often.
constexpr unsigned Throws = 12, DoorThrows = 60;
// Places every item of a new game. False if these rules and this seed have none.
inline bool Arrange(Layout layout, uint32_t seed, Placement& out, World* made = nullptr) {
    const auto shut = layout.Shut;
    if (!layout.Rules.Full() || !Playable(layout, seed)) return false;
    const auto how = ShuffleOf(layout, seed);
    const auto base = OpenWorld(layout, seed);
    const auto& map = *base.Rules;
    std::vector<bool> excluded(map.PlaceCount);
    for (unsigned i = 0; i < map.PlaceCount; ++i) excluded[i] = map.Places[i].Check > 1 && shut.Has(map.Places[i].Code);
    const auto doors = DoorsOf(layout.Rules);
    for (unsigned n = 0; n < (doors.Any() ? DoorThrows : Throws); ++n) {
        Filler fill(base, how, uint64_t(seed) << 16 | uint64_t(layout.Mq) << 8 | n);
        if (!fill.Collect(excluded)) continue;
        out.Turns.clear();
        if (doors.Any()) {
            Dice dice{uint64_t(seed) << 16 | uint64_t(layout.Mq) << 8 | 0x80 | n};
            const auto items = fill.Owed();
            if (!DoorShuffler(fill.Game, doors, dice, items, how.Guarantee == Randomizer::Settings::ReachAll).Run(out.Turns)) continue;
            fill.Survey(LeadsOneWay);
        }
        if (!fill.Place()) continue;
        out.Entries.clear();
        for (auto i : fill.Placed)
            if (fill.Game.Holds[i]) out.Entries.push_back({map.Places[i].Code, Items[fill.Game.Holds[i]].Code});
        std::sort(out.Entries.begin(), out.Entries.end(), [](const auto& a, const auto& b) { return a.Place < b.Place; });
        if (made) *made = fill.Game;
        return true;
    }
    return false;
}

// A stored game's world. Places which it does not name are the unmodified game's.
// Also which dungeons were done before it began, as bits from the first one, and the
// places of the rewards which came with them.
inline World Restore(Layout layout, uint32_t seed, const Placement& items, uint16_t* done, std::vector<uint16_t>* free) {
    (void)ResolveStarting(layout, seed);
    const auto how = ShuffleOf(layout, seed);
    Filler fill(OpenWorld(layout, seed), how, 1);
    (void)fill.Collect({});
    Follow(fill.Game, items.Turns);
    fill.Survey(LeadsOneWay);
    auto& world = fill.Game;
    const auto& map = *world.Rules;
    for (unsigned i = 0; i < map.PlaceCount; ++i) {
        if (fill.IsOpen(i) || fill.IsShelf(i)) world.Holds[i] = Item::None;
        const auto* entry = map.Places[i].Check > 1 ? items.Find(map.Places[i].Code) : nullptr;
        if (!entry) continue;
        world.Holds[i] = ItemCoded(entry->Item);
        // Which trade item is in the game was drawn with the rest.
        if (!how.AdultTrades && std::find(std::begin(AdultTrade), std::end(AdultTrade), world.Holds[i]) != std::end(AdultTrade))
            world.Settings[selected_adult_trade_item] = FirstTrade(world.Holds[i]);
    }
    fill.Precomplete();
    if (done) *done = fill.Done();
    if (free) *free = fill.Free();
    return world;
}

inline bool Parse(std::string_view text, bool mq, Placement& out) {
    out.Entries.clear();
    out.Turns.clear();
    if (const auto split = text.find(':'); split != text.npos) {
        const auto turns = text.substr(split + 1);
        text = text.substr(0, split);
        if (turns.empty() || turns.size() % 8) return false;
        const auto there = [](unsigned way) { return way < WayCount && Ways[way].From; };
        for (unsigned at = 0, last = 0; at < turns.size(); at += 8) {
            unsigned way, as;
            if (!Randomizer::Settings::Hex4(turns, at, way) || !Randomizer::Settings::Hex4(turns, at + 4, as) || (at && way <= last) ||
                !there(way) || !there(as) || way == as) return false;
            out.Turns.push_back({uint16_t(way), uint16_t(as)});
            last = way;
        }
    }
    if (text.empty() || text.size() % 8) return false;
    const auto& map = mq ? MqMap : NormalMap;
    for (unsigned at = 0, last = 0; at < text.size(); at += 8) {
        unsigned place, item;
        if (!Randomizer::Settings::Hex4(text, at, place) || !Randomizer::Settings::Hex4(text, at + 4, item) || (at && place <= last) ||
            PlaceCoded(map, place) == MaxPlaces || !ItemCoded(item)) return false;
        out.Entries.push_back({uint16_t(place), uint16_t(item)});
        last = place;
    }
    return true;
}

// For new games of either kind. The items are only filled in for the full pool.
inline bool Accept(const Layout& layout, uint32_t seed, Placement& items) {
    items.Entries.clear();
    items.Turns.clear();
    if (layout.Rules.Full()) return Arrange(layout, seed, items);
    Rewards early{};
    return Validate(layout, seed, early);
}

// The first seed from here on which the rules accept, or 0.
inline uint32_t Roll(const Layout& layout, uint32_t seed, Placement& items) {
    for (unsigned i = 0; i < (layout.Rules.Full() ? 6U : 64U); ++i, seed = seed % MaxSeed + 1)
        if (Accept(layout, seed, items)) return seed;
    return 0;
}

} // namespace Logic
} // namespace Oot3dA32Window::Randomizer
