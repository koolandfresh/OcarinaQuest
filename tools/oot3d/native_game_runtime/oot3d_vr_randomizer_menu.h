// The settings pages as a table: the reference's tabs, sections and order, and what
// each line shows and changes. Drawing them belongs to oot3d_vr_file_select.cpp.
#pragma once
#include "oot3d_vr_randomizer.h"

#include <string>
#include <vector>

namespace Oot3dA32Window::Randomizer::Pages {
namespace O = Settings;

// Lines kept in the older rule words. The last three are only for the early chests;
// the full item pool has settings of its own for them.
enum class Own : uint8_t { None, Age, Interiors, Spawns, KokiriSword, Maps, Compasses, Damage, Time, HeroMode };
struct Line {
    Own Rule;
    O::Field Field;
    const char *Label, *Help;
    constexpr Line(O::Field field, const char* help) : Rule(Own::None), Field(field), Label(O::Rows[field].Label), Help(help) {}
    constexpr Line(Own rule, const char* label, const char* help) : Rule(rule), Field(O::FieldCount), Label(label), Help(help) {}
};
enum Tab : uint8_t { MainRules, DetailedLogic, StartingInventory, OtherRules };
struct Section {
    Tab Page;
    const char* Name;
    const Line* Lines;
    unsigned Count;
};

constexpr Line OpenLines[] = {
    {O::RandomRules, "Draws every choice under Main Rules from the seed."},
    {O::OpenForest, "Closed Forest needs the Deku Tree before Link can leave."},
    {O::KakarikoGate, "The way to Death Mountain. The mask shop opens with Zelda's letter."},
    {O::DoorOfTime, "What opens the Door of Time in the temple."},
    {O::ZoraFountain, "Always Open takes Ruto's letter out of the game."},
    {O::GerudoFortress, "The carpenters Link has to free. Open gives him the membership card."},
    {O::ShortcutMode, "Opens the quickest way to a dungeon's boss."},
    {O::Shortcuts, "Choose Specific Dungeons above to pick them."},
    {O::Bridge, "What makes the bridge to Ganon's Castle appear. Vanilla: two medallions and the Light Arrows."},
    {O::BridgeMedallions, "How many of the six it takes."},
    {O::BridgeStones, "How many of the three it takes."},
    {O::BridgeRewards, "How many medallions and stones together it takes."},
    {O::BridgeTokens, "How many tokens it takes."},
    {O::BridgeHearts, "How many hearts your life needs to hold."},
    {O::TrialsRandom, "Any number from none to all six."},
    {O::Trials, "How many barriers Ganon's Castle has. Which ones is drawn."},
};
constexpr Line WorldLines[] = {
    {Own::Age, "Starting Age", "Closed Forest always starts as a child."},
    {O::EmptyMode, "A finished dungeon holds nothing you need, and you start with its reward."},
    {O::EmptyDungeons, "Choose which dungeons are finished."},
    {O::EmptyRewards, "Choose the rewards whose dungeons are finished."},
    {O::EmptyCount, "How many dungeons are finished. Which ones is drawn."},
    {Own::Interiors, "Shuffle Interior Entrances", "Supported houses only. All Interiors adds Link's house."},
    {O::Interiors, "Houses and Great Fairies. All adds the Windmill, Link's house, the Temple of Time and the Potion Shop."},
    {O::HideoutDoors, "Mixes the doors of the Thieves' Hideout with the other interiors."},
    {O::FortressHeart, "A heart piece above the jail which a child can reach by these doors."},
    {O::Grottos, "Grottos, graves, small Fairy Fountains and the Lost Woods Stage."},
    {O::DungeonDoors, "Both ages can go into the Deku Tree, the Fire Temple and the well."},
    {O::BossDoors, "Age-Restricted keeps child and adult bosses apart. Full mixes them."},
    {O::TowerDoor, "Mixes the way up to Ganon's Tower with the boss doors."},
    {O::OverworldDoors, "The ways between areas outdoors."},
    {O::RiverExit, "Where the river in Gerudo Valley leads."},
    {O::OwlDrops, "Where Kaepora Gaebora flies you from Lake Hylia and Death Mountain."},
    {O::WarpSongs, "Where each of the six warp songs leads."},
    {O::Spawns, "Where you start when you load a game outside a dungeon. Child skips the opening cutscene."},
    {Own::Spawns, "Randomize Overworld Spawns", "Where the adventure opens. It needs the matching age."},
    {O::TriforceHunt, "Find pieces of the Triforce to win. The game is saved, and the story ends."},
    {O::TriforceCount, "How many pieces there are."},
    {O::TriforceGoal, "How many pieces win the game."},
    {O::FreeBombchus, "The first Bombchus bring their bag. Then you find more wherever bombs can be found."},
};
constexpr Line ShuffleLines[] = {
    {O::ShuffleSongs, "Where the songs can be. Anywhere mixes them with every other item."},
    {O::Shops, "Mixes the shops' goods. With items, so many of each shop are special deals from the item pool, sold once."},
    {O::Prices, "What the special deals cost. Weighted: more often towards the cheaper end."},
    {O::LeastPrice, "The least which a special deal can cost."},
    {O::MostPrice, "The most which a special deal can cost. Over 99 takes a bigger wallet."},
    {O::Tokensanity, "The Gold Skulltulas' tokens join the pool, each with an item in its place."},
    {O::Scrubs, "Each business scrub sells one item, once. This also sets what they ask for it."},
    {O::ChildTrades, "The chosen ones are found, not given. Choose which to hold in the pause menu."},
    {O::AdultTradeShuffle, "On: every chosen trade item is in the pool. Off: one of them is."},
    {O::AdultTrades, "The trade items Biggoron's sequence can start from."},
    {O::LooseItems, "The rupees and hearts which lie about. They look like what they hold, or like a heart piece."},
    {O::Pots, "Each pot's contents join the pool."},
    {O::EmptyPots, "Pots with nothing inside join as well."},
    {O::Crates, "Each crate's contents join the pool."},
    {O::EmptyCrates, "Crates with nothing inside join as well."},
    {O::Cows, "Epona's Song in front of a cow gives an item, once. It needs no bottle."},
    {O::Hives, "Each beehive's contents join the pool."},
    {O::Wonders, "The invisible spots which give something when you touch or shoot them."},
    {Own::KokiriSword, "Shuffle Kokiri Sword", "Puts the Kokiri Sword into the early item pool."},
    {O::KokiriSword, "Off keeps it in its chest."},
    {O::Ocarinas, "Saria's and Zelda's ocarinas. Without one no song can be played."},
    {O::GerudoCard, "The membership card for freeing the carpenters."},
    {O::Beans, "One pack of ten beans, and the bean seller's place."},
    {O::Merchants, "Medigoron, Granny's shop and the carpet merchant."},
    {O::FrogRupees, "The frogs' five rupee rewards in Zora's River."},
    {O::HundredTokens, "The reward for all 100 tokens."},
    {O::Loach, "The Hyrule Loach's prize joins the shuffle. Easier: it is always there, and so is the sinking lure."},
    {O::Notes, "The Ocarina starts without its five notes. Each is an item, and songs need the notes they are made of."},
};
constexpr Line DungeonLines[] = {
    {O::ShuffleRewards, "The Spiritual Stones and Medallions."},
    {Own::Maps, "Maps", "Own Dungeon uses the map and compass chests in each dungeon."},
    {O::Maps, "Own Dungeon keeps each map inside its dungeon."},
    {Own::Compasses, "Compasses", "Own Dungeon uses the map and compass chests in each dungeon."},
    {O::Compasses, "Own Dungeon keeps each compass inside its dungeon."},
    {O::SmallKeys, "Keysy opens every lock. Keysanity can put a key anywhere."},
    {O::HideoutKeys, "The keys to the carpenters' cells in Gerudo's Fortress."},
    {O::GameKeys, "With its keys in the pool, the game's doors stay open and both chests of a room can be opened."},
    {O::RingMode, "A key ring holds all small keys of its dungeon."},
    {O::Rings, "Choose Dungeons above to pick them."},
    {O::RingBossKey, "Each ring also brings its dungeon's Boss Key."},
    {O::BossKeys, "Keysy opens every boss door but Ganon's."},
    {O::GanonKey, "The key to Ganon's Tower. It can also be a gift for reaching a goal."},
    {O::GanonMedallions, "How many of the six bring the key."},
    {O::GanonStones, "How many of the three bring the key."},
    {O::GanonRewards, "How many medallions and stones together bring the key."},
    {O::GanonTokens, "How many tokens bring the key."},
    {O::GanonHearts, "How many hearts your life needs to hold to bring the key."},
    {O::SilverRupees, "A puzzle's door opens once you have found all of its silver rupees, wherever they are."},
    {O::PouchMode, "A pouch holds all silver rupees of its puzzle."},
    {O::Pouches, "Choose Puzzles above to pick them."},
    {O::GuideHints, "What a map or compass tells as you find it. With reward info the Temple of Time's altar no longer does."},
};
constexpr Line LogicLines[] = {
    {O::Reachable, "All: every check can be collected. Required Only: the game can be finished."},
    {O::NightTokens, "No Gold Skulltula of the night is asked of you before you have the Sun's Song."},
};
constexpr Line TimeLines[] = {
    {O::RauruGift, "What waits beyond the Door of Time is yours as the game begins. Forced: it is always a stone or medallion."},
    {O::SkipTower, "With Ganondorf beaten the last fight begins at once, without the way down the falling tower."},
    {O::SkipStealth, "The hole in the castle's wall leads straight to Zelda, past all the guards."},
    {O::SkipRace, "Epona is yours from the start. Her song still calls her."},
    {O::ShortGames, "Dampé's race and the horseback archery give both prizes at once if you are good enough."},
    {O::MaskQuest, "The mask shop has every mask to lend, and none has to be sold first."},
    {O::FastChests, "Every chest opens with a kick. Off: the large ones take their time."},
    {O::Scarecrow, "Fast: Pierre comes as soon as you take out the ocarina. Free: also without teaching him a song first."},
    {O::FastHood, "The Bunny Hood makes you run half as fast again."},
    {O::KeepMasks, "A mask stays on as you go from place to place."},
    {O::PlantBeans, "The magic beans were planted long ago. Their leaves wait for the adult."},
    {O::RutoReady, "Ruto waits on the first floor of Jabu-Jabu's Belly."},
    {O::FastBoat, "The ship in the Shadow Temple goes faster."},
    {O::RandomCuccos, "Draws from 0 to 7 from the seed."},
    {O::Cuccos, "How many have to be in the pen before their keeper thanks you."},
    {O::RandomPoes, "Draws from 1 to 10 from the seed."},
    {O::Poes, "How many the collector buys before he gives his prize."},
};
constexpr Line HintLines[] = {
    {O::ClearHints, "The stones name things and places plainly. Off: they speak in riddles."},
    {O::StoneHints, "Gossip Stones tell where things are. Choose what you need to hear them."},
    {O::HintSpread, "How many hints of each kind there are. Useless tells only jokes."},
    {O::OtherHints, "People, signs and books which tell what is theirs to give."},
    {O::ChestLooks, "Classic: large chests hold major items, small ones all others, and Boss Keys keep their own."},
    {O::MinorChests, "These come in large chests as well."},
    {O::HiddenChests, "Chests are seen only through the Lens of Truth. They open without it."},
};
constexpr Line GameplayLines[] = {
    {O::Melodies, "Other notes for the songs. The songs' page in the pause menu shows each one you know."},
    {O::Texts, "People and signs say what others should. For laughs: All takes the hints along too."},
    {Own::Damage, "Damage Multiplier", "Master Quest and Double Defence still apply. OHKO means one hit defeats you."},
    {O::Bonks, "Rolling into a wall or a tree hurts. The damage multiplier does not change it."},
    {Own::Time, "Starting Time of Day", "Changing the time skips the opening cutscene."},
    {O::BlueArrows, "Ice Arrows melt red ice and break the mud walls of Dodongo's Cavern."},
    {O::LensGame, "Without the Lens of Truth and magic the treasure chest game is always lost."},
    {Own::HeroMode, "Hero Mode", "Removes heart drops from enemies and objects."},
    {O::OneMajor, "Each dungeon holds exactly one major item."},
};
constexpr Line PoolLines[] = {
    {O::ItemPool, "Plentiful doubles the major items. Minimal leaves only what is needed."},
    {O::IceTraps, "False gifts which freeze Link."},
    {O::TrapPercent, "How much of the junk in the pool turns into Ice Traps."},
    {O::TrapCount, "How many junk items in the pool turn into Ice Traps."},
    {O::TrapLook, "What an Ice Trap passes for, in a shop or in a chest which shows its contents."},
};
template<std::size_t N>
constexpr Section Part(Tab page, const char* name, const Line (&lines)[N]) { return {page, name, lines, unsigned(N)}; }
// A section without lines has its own page: the location lists.
constexpr Section Sections[] = {
    Part(MainRules, "Open", OpenLines), Part(MainRules, "World", WorldLines), Part(MainRules, "Shuffle", ShuffleLines),
    Part(MainRules, "Shuffle Dungeon Items", DungeonLines),
    Part(DetailedLogic, "General", LogicLines), {DetailedLogic, "Exclude Locations", nullptr, 0},
    Part(OtherRules, "Timesavers", TimeLines), Part(OtherRules, "Hints and Information", HintLines), Part(OtherRules, "Gameplay Changes", GameplayLines), Part(OtherRules, "Item Pool", PoolLines),
};
constexpr unsigned SectionCount(unsigned tab) {
    unsigned n = 0;
    for (const auto& section : Sections) n += section.Page == tab;
    return n;
}
constexpr const Section* SectionOf(unsigned tab, unsigned index) {
    for (const auto& section : Sections)
        if (section.Page == tab && !index--) return &section;
    return nullptr;
}

constexpr const char* InteriorChoices[] = {"Off", "Simple Interiors", "All Interiors"};
constexpr unsigned SimpleInteriors = TravelRules & ~MoveHome;
constexpr unsigned InteriorMode(unsigned pool) { return !(pool & TravelRules) ? 0 : (pool & MoveHome) ? 2 : 1; }

// Numbers and lists which belong to one choice of another line are left out with any other.
constexpr bool Asked(O::Field field, const O::Values& r) {
    switch (field) {
    case O::BridgeMedallions: return r[O::Bridge] == O::BridgeByMedallions;
    case O::BridgeStones: return r[O::Bridge] == O::BridgeByStones;
    case O::BridgeRewards: return r[O::Bridge] == O::BridgeByRewards;
    case O::BridgeTokens: return r[O::Bridge] == O::BridgeByTokens;
    case O::BridgeHearts: return r[O::Bridge] == O::BridgeByHearts;
    case O::EmptyDungeons: return r[O::EmptyMode] == O::EmptyChosen;
    case O::EmptyRewards: return r[O::EmptyMode] == O::EmptyByReward;
    case O::EmptyCount: return r[O::EmptyMode] == O::EmptyByCount;
    case O::TriforceCount: case O::TriforceGoal: return r[O::TriforceHunt] != 0;
    case O::GanonMedallions: return !r[O::TriforceHunt] && r[O::GanonKey] == O::GanonByMedallions;
    case O::GanonStones: return !r[O::TriforceHunt] && r[O::GanonKey] == O::GanonByStones;
    case O::GanonRewards: return !r[O::TriforceHunt] && r[O::GanonKey] == O::GanonByRewards;
    case O::GanonTokens: return !r[O::TriforceHunt] && r[O::GanonKey] == O::GanonByTokens;
    case O::TrapPercent: return r[O::IceTraps] == O::TrapsByPercent;
    case O::TrapCount: return r[O::IceTraps] == O::TrapsByCount;
    case O::MinorChests: return r[O::ChestLooks] != 0;
    case O::EmptyPots: return r[O::Pots] != 0;
    case O::EmptyCrates: return r[O::Crates] != 0;
    case O::Prices: return r[O::Shops] > O::ShopsMixed;
    case O::LeastPrice: case O::MostPrice: return r[O::Shops] > O::ShopsMixed && r[O::Prices] != O::PricesNative;
    case O::PouchMode: return r[O::SilverRupees] > O::SilverInPlace;
    case O::Pouches: return r[O::SilverRupees] > O::SilverInPlace && r[O::PouchMode] == O::PouchesChosen;
    case O::GanonHearts: return !r[O::TriforceHunt] && r[O::GanonKey] == O::GanonByHearts;
    default: return true;
    }
}

// Whether the rules' generator knows the line at all
constexpr bool Shown(const Line& line, const Layout& l) {
    if (line.Rule == Own::KokiriSword || line.Rule == Own::Maps || line.Rule == Own::Compasses || line.Rule == Own::Interiors || line.Rule == Own::Spawns)
        return !l.Rules.Full();
    return line.Rule != Own::None || line.Field < O::FirstPoolField || line.Field > O::LastPoolField ||
           (l.Rules.Full() && Asked(line.Field, l.Rules));
}
inline std::vector<const Line*> Shown(const Section& section, const Layout& l) {
    std::vector<const Line*> lines;
    for (unsigned i = 0; i < section.Count; ++i) if (Shown(section.Lines[i], l)) lines.push_back(&section.Lines[i]);
    return lines;
}

// Whether the line belongs to the rules which the seed draws
constexpr bool Drawn(const Line& line) {
    if (line.Field == O::RandomRules) return false;
    for (const auto& section : Sections)
        if (section.Page == MainRules)
            for (unsigned i = 0; i < section.Count; ++i)
                if (section.Lines[i].Rule == line.Rule && section.Lines[i].Field == line.Field) return true;
    return false;
}

// Whether the line can be changed as things stand
constexpr bool Active(const Line& line, const Layout& l) {
    if (!Shown(line, l)) return false;
    if (l.Rules.Full() && l.Rules[O::RandomRules] && Drawn(line)) return false;
    if (line.Field == O::Rings) return l.Rules[O::RingMode] == O::RingsChosen;
    if (line.Field == O::RingBossKey) return l.Rules[O::RingMode] != O::RingsOff;
    if (line.Field == O::AdultTradeShuffle) return l.Rules.Chosen(O::AdultTrades) != 0;
    if (line.Rule == Own::Age) return l.Rules[O::OpenForest] != O::ForestClosed;
    if (line.Field == O::HideoutDoors) return l.Rules[O::Interiors] != 0;
    if (line.Field == O::FortressHeart) return l.Rules[O::Interiors] && l.Rules[O::HideoutDoors];
    if (line.Field == O::Trials) return !l.Rules[O::TrialsRandom];
    if (line.Field == O::Cuccos) return !l.Rules[O::RandomCuccos];
    if (line.Field == O::Poes) return !l.Rules[O::RandomPoes];
    if (line.Field == O::RutoReady) return !l.Mq;
    if (line.Field == O::LensGame) return l.Rules[O::GameKeys] == O::GameKeysInPlace;
    if (line.Field == O::GanonKey) return !l.Rules[O::TriforceHunt];
    if (line.Field == O::HintSpread || line.Field == O::ClearHints) return l.Rules[O::StoneHints] != O::StonesSilent;
    if (line.Field == O::TowerDoor) return l.Rules[O::BossDoors] != 0;
    if (line.Field == O::Shortcuts) return l.Rules[O::ShortcutMode] == O::ShortcutsChosen;
    return true;
}

inline std::string Value(const Line& line, const Layout& l) {
    const auto on = [](bool is) { return std::string(is ? "On" : "Off"); };
    switch (line.Rule) {
    case Own::None: return O::Shown(l.Rules, line.Field);
    case Own::Age: return AgeLabel(l.Pool);
    case Own::Interiors: return InteriorChoices[InteriorMode(l.Pool)];
    case Own::Spawns: return (l.Pool & ForestStart) && (l.Pool & RegionalStart) ? "Child, Adult" :
                             (l.Pool & ForestStart) ? "Child" : (l.Pool & RegionalStart) ? "Adult" : "Off";
    case Own::KokiriSword: return on(l.Pool & 1U);
    case Own::Maps: return GuideLabels[Policy(l.Starter, MapShift)];
    case Own::Compasses: return GuideLabels[Policy(l.Starter, CompassShift)];
    case Own::Damage: return Starting::DamageLabels[Starting::DamageIndex(l.Extras)];
    case Own::Time: return Times[TimeIndex(l.Pool)].label;
    case Own::HeroMode: return on(l.Extras & Starting::HeroMode);
    }
    return {};
}

// Keep what depends on a changed line in step with it, as the reference does.
inline void Settle(Layout& l) {
    if (l.Rules[O::OpenForest] == O::ForestClosed) l.Pool &= ~(AgeMask | RegionalStart);
    if (!(l.Pool & AgeMask)) l.Pool &= ~RegionalStart;
    if (l.Pool & AdultStart) l.Pool &= ~ForestStart;
    if (l.Rules.Full()) {
        // The full pool has its own ways and starts.
        l.Pool &= ~(TravelRules | ForestStart | RegionalStart);
        if (!l.Rules[O::Interiors]) l.Rules.Set(O::HideoutDoors, 0);
        if (!l.Rules[O::HideoutDoors]) l.Rules.Set(O::FortressHeart, O::HeartRemoved);
        if (!l.Rules[O::BossDoors]) l.Rules.Set(O::TowerDoor, 0);
        // The goal can ask for no more pieces than there are.
        if (l.Rules.Amount(O::TriforceGoal) > l.Rules.Amount(O::TriforceCount)) l.Rules.Set(O::TriforceGoal, l.Rules[O::TriforceCount]);
        if (l.Rules.Amount(O::MostPrice) < l.Rules.Amount(O::LeastPrice)) l.Rules.Set(O::MostPrice, l.Rules[O::LeastPrice]);
        for (const auto field : {O::Prices, O::LeastPrice, O::MostPrice, O::TrapPercent, O::TrapCount}) if (!Asked(field, l.Rules)) l.Rules.Set(field, O::Rows[field].Default);
        for (const auto field : {O::EmptyPots, O::EmptyCrates, O::PouchMode}) if (!Asked(field, l.Rules)) l.Rules.Set(field, 0);
        for (const auto list : {O::EmptyDungeons, O::EmptyRewards, O::Pouches, O::MinorChests})
            if (!Asked(list, l.Rules)) for (unsigned i = 0; i < O::Rows[list].Count; ++i) l.Rules.Switch(list, i, false);
    }
    if (l.Rules[O::ShortcutMode] != O::ShortcutsChosen)
        for (unsigned i = 0; i < O::Rows[O::Shortcuts].Count; ++i) l.Rules.Switch(O::Shortcuts, i, false);
    if (l.Rules[O::RingMode] != O::RingsChosen)
        for (unsigned i = 0; i < O::Rows[O::Rings].Count; ++i) l.Rules.Switch(O::Rings, i, false);
    if (l.Rules[O::RingMode] == O::RingsOff) l.Rules.Set(O::RingBossKey, 0);
    if (!l.Rules.Chosen(O::AdultTrades)) l.Rules.Set(O::AdultTradeShuffle, 0);
    l.Excluded = l.Rules.Full() ? 0 : l.Excluded & Excludable(l);
}

// The next choice, or by so many for a number, which stops at its ends. A list has
// its own page and is not changed here.
inline void Change(const Line& line, Layout& l, int by = 1) {
    if (!Active(line, l)) return;
    switch (line.Rule) {
    case Own::None: {
        const auto& row = O::Rows[line.Field];
        if (row.List()) return;
        const int count = row.Count, now = int(l.Rules[line.Field]);
        l.Rules.Set(line.Field, unsigned(row.What == O::Kind::Number ? std::clamp(now + by, 0, count - 1) :
                                                                       ((now + by) % count + count) % count));
        break;
    }
    case Own::Age: {
        const unsigned age = l.Pool & AgeMask;
        l.Pool = (l.Pool & ~AgeMask) | (!age ? AdultStart : age == AdultStart ? RandomAge : 0U);
        break;
    }
    case Own::Interiors: {
        const unsigned mode = InteriorMode(l.Pool);
        l.Pool = (l.Pool & ~TravelRules) | (mode == 0 ? SimpleInteriors : mode == 1 ? TravelRules : 0U);
        break;
    }
    case Own::Spawns: {
        // Through the choices which the starting age leaves
        const bool child = !(l.Pool & AdultStart), adult = (l.Pool & AgeMask) != 0;
        unsigned now = ((l.Pool & ForestStart) ? 1U : 0U) | ((l.Pool & RegionalStart) ? 2U : 0U);
        do now = (now + 1) & 3U; while (((now & 1U) && !child) || ((now & 2U) && !adult));
        l.Pool = (l.Pool & ~(ForestStart | RegionalStart)) | (now & 1U ? ForestStart : 0U) | (now & 2U ? RegionalStart : 0U);
        break;
    }
    case Own::KokiriSword: l.Pool ^= 1U; break;
    case Own::Maps:
    case Own::Compasses:
        l.Pool |= AllGuides;
        l.Starter = NextPolicy(l.Starter, line.Rule == Own::Maps ? MapShift : CompassShift);
        break;
    case Own::Damage: l.Extras = Starting::NextDamage(l.Extras); break;
    case Own::Time: l.Pool = (l.Pool & ~TimeMask) | (((TimeIndex(l.Pool) + 1) % unsigned(std::size(Times))) << TimeShift); break;
    case Own::HeroMode: l.Extras ^= Starting::HeroMode; break;
    }
    Settle(l);
}

// The reference's weights for Randomize Main Rule Settings. The counts of what the
// bridge and the key ask for, finished dungeons and the trades stay at their defaults.
inline Layout Draw(Layout l, uint32_t seed) {
    if (!l.Rules.Full() || !l.Rules[O::RandomRules]) return l;
    Logic::Dice dice{(uint64_t(seed) << 1 | l.Mq) ^ 0x5d1c3f7702a946ebULL};
    auto& rules = l.Rules;
    for (const auto& section : Sections)
        if (section.Page == MainRules)
            for (unsigned i = 0; i < section.Count; ++i) {
                const auto field = section.Lines[i].Field;
                if (field == O::FieldCount) continue;
                const auto& row = O::Rows[field];
                if (!row.List()) rules.Set(field, row.Default);
                else for (unsigned k = 0; k < row.Count; ++k) rules.Switch(field, k, k < 16 && (row.Default >> k & 1));
            }
    rules.Set(O::RandomRules, 0);
    const auto weigh = [&](O::Field field, std::initializer_list<unsigned> weights) {
        unsigned all = 0, at = 0;
        for (auto w : weights) all += w;
        unsigned left = dice.Below(all);
        for (auto w : weights) {
            if (left < w) break;
            left -= w, ++at;
        }
        rules.Set(field, at);
    };
    for (auto field : {O::TriforceHunt, O::OpenForest, O::KakarikoGate, O::DoorOfTime, O::ZoraFountain, O::GerudoFortress, O::HideoutDoors,
                       O::Grottos, O::BossDoors, O::TowerDoor, O::OverworldDoors, O::RiverExit, O::OwlDrops, O::WarpSongs, O::FreeBombchus,
                       O::Tokensanity, O::LooseItems, O::Pots, O::Crates, O::Cows, O::Hives, O::Wonders, O::KokiriSword, O::Ocarinas, O::GerudoCard, O::Beans,
                       O::Merchants, O::FrogRupees, O::HundredTokens, O::Loach, O::Notes, O::ShuffleRewards, O::Maps, O::Compasses, O::SmallKeys,
                       O::HideoutKeys, O::GameKeys, O::BossKeys, O::SilverRupees}) rules.Set(field, dice.Below(O::Rows[field].Count));
    weigh(O::Bridge, {1, 1, 1, 1, 1});
    weigh(O::GanonKey, {4, 2, 2, 0, 0, 0, 4, 1});
    weigh(O::Interiors, {2, 1, 1});
    weigh(O::DungeonDoors, {2, 1, 1});
    weigh(O::ShuffleSongs, {2, 1, 1});
    weigh(O::Shops, {6, 1, 1, 1, 1, 1, 1});
    weigh(O::Scrubs, {1, 1});
    for (unsigned k = 0; k < O::Rows[O::Spawns].Count; ++k) rules.Switch(O::Spawns, k, dice.Below(2));
    rules.Set(O::TrialsRandom, 1);
    l.Pool = (l.Pool & ~(AgeMask | TravelRules | ForestStart | RegionalStart)) | RandomAge;
    Settle(l);
    return l;
}

// Restore defaults. The VR extensions are not the reference's and stay as they are.
constexpr Layout NewGame(bool mq, unsigned vr = 0) {
    auto l = Randomizer::NewGame(mq);
    l.Pool |= vr & (SkipIntro | EnemyMask);
    return l;
}

} // namespace Oot3dA32Window::Randomizer::Pages
