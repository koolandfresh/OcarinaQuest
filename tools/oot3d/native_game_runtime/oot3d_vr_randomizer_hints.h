// What the Gossip Stones and a few other texts tell of a game with the full item
// pool. Everything is worked out from the game's own record and nothing is stored,
// so a hint is always true for the items as they were placed. The texts are in
// oot3d_vr_randomizer_sayings.h.
#pragma once
#include "oot3d_vr_randomizer_sayings.h"

#include <set>

namespace Oot3dA32Window::Randomizer::Hints {

enum Topic : uint8_t { OnTrials, OnAlways, OnWay, OnFoolish, OnItem, OnSong, OnOutside, OnDungeon, OnEntrance, OnAnything, OnNothing, TopicCount };
constexpr const char* TopicNames[] = {"trial", "always", "way of the hero", "foolish", "item", "song", "overworld", "dungeon", "entrance", "random", "junk"};
static_assert(std::size(TopicNames) == TopicCount);
// How often each topic comes, and on how many stones each of its hints stands.
// Trials and Always come first, whatever the weights say.
struct Spread { std::array<uint8_t, TopicCount> Weight, Copies; };
// In the order of Settings::SpreadChoices. The weights are doubled, to hold halves.
constexpr Spread Spreads[] = {
    {{0, 0, 7, 4, 10, 2, 4, 3, 4, 12, 6}, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}},      // Balanced
    {{0, 0, 6, 4, 2, 1, 2, 2, 2, 4, 0}, {1, 2, 2, 1, 1, 1, 1, 1, 1, 1, 0}},        // Strong
    {{0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0}, {2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2}},        // Tournament
    {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}},        // Useless
    {{0, 0, 6, 6, 0, 1, 3, 3, 4, 0, 0}, {1, 2, 2, 1, 0, 1, 1, 1, 1, 0, 0}},        // Very Strong
};
static_assert(std::size(Spreads) == std::size(O::SpreadChoices));

struct Hint {
    Topic About = OnNothing;
    std::string Text;
    uint16_t Place = MaxPlaces;             // What it is about, if that is one place
};
struct Tellings {
    std::array<Hint, StoneCount> Stones;    // Without a text a stone keeps the game's own
    // The area of each reward, in the order of Settings::RewardItems. 1 is with Link.
    std::array<uint8_t, 9> Rewards{};
    uint8_t Hook = 0, Light = 0;            // Where the first of each is, or 1
    std::array<std::string, 6> Songs;       // Where the warp songs lead
    std::array<std::string, 2> Owls;        // From the lake and from the mountain
    // What the cursed family gives for 10 to 50 and for 100 tokens, the frogs, the
    // Poe collector, and the stage in the Lost Woods for the Skull Mask and the Mask of
    // Truth. Empty where the game has its own.
    std::array<std::string, 6> Family;
    std::string Frogs, Poes, Skull, Truth;
    // What the merchants of Merchants sell for the first time
    std::array<std::string, 4> Sales;
    // By dungeon, from FirstDungeon on: the area of its entrance, and whose lair is in it
    std::array<uint8_t, 12> Doors{};
    std::array<std::string, 12> Lairs;
};

class Teller {
public:
    World Game;
    Search Whole;
    std::vector<uint16_t> Open;             // The places which the game shuffled

    Teller(const Layout& layout, uint32_t seed, const Placement& items)
        : Game(Restore(layout, seed, items)), Whole(Solve(Game)), Rules(layout.Rules), Seed(seed), Turns(items.Turns),
          Plainly(Rules[O::ClearHints] != 0), Where(Areas(Game, LeadsOneWay)), Usual(UsualAreas(layout.Mq)), Luck{seed * 7919ULL + 40} {
        for (unsigned i = 0; i < Game.Rules->PlaceCount; ++i)
            if (Game.Rules->Places[i].Check > 1 && Game.Holds[i] && items.Find(Game.Rules->Places[i].Code)) Open.push_back(uint16_t(i));
    }
    unsigned AreaOf(unsigned place) const { return Where[Game.Rules->Places[place].Region]; }
    Search Without(unsigned place) const {
        auto world = Game;
        world.Holds[place] = Item::None;
        return Solve(world);
    }
    // Whether Link can hear a stone as far as this search goes
    bool Hears(const Search& found, unsigned stone) const {
        const auto& at = Game.Rules->Stones[stone];
        const unsigned how = Rules[O::StoneHints];
        if (how == O::StonesMask && !found.Owned[Item::Mask_of_Truth]) return false;
        if (how == O::StonesAgony && !found.Owned[Item::Stone_of_Agony]) return false;
        for (auto age : {AsChild, AsAdult}) {
            if (age == AsAdult && how == O::StonesMask) continue;       // Only a child can wear it.
            if (found.At(at.Region, age) && found.Test(at.Rule, age, at.Region)) return true;
        }
        return false;
    }
    // Places without whose item the game cannot be won
    const std::vector<uint16_t>& Needed() {
        if (std::exchange(counted, true) || !Whole.Won()) return needed;
        for (auto place : Open) {
            const auto& info = Items[Game.Holds[place]];
            if (!info.Advances || info.Kind == RewardItem || info.Kind == TokenItem || AreaOf(place) < 2 || !Whole.Has(place)) continue;
            if (info.Home && info.Home == AreaOf(place)) continue;
            if (!Without(place).Won()) needed.push_back(place);
        }
        return needed;
    }
    // Whether an item can matter outside of its own dungeon
    bool Matters(unsigned place) const {
        const auto item = Game.Holds[place];
        const auto& info = Items[item];
        const bool heart = item == Item::Piece_of_Heart || item == Item::Heart_Container || item == Item::Piece_of_Heart_Treasure_Chest_Game;
        if (heart || info.Kind == TokenItem) {
            const auto goals = O::GoalsOf(Rules, Seed);
            const auto needs = heart ? O::Needs::Hearts : O::Needs::Tokens;
            return goals.Bridge.What == needs || goals.Key.What == needs;
        }
        if (!info.Advances) return item == Item::Biggoron_Sword || item == Item::Double_Defense;
        return !info.Home || info.Home != AreaOf(place);
    }

    Tellings Tell() {
        if (Rules[O::StoneHints] != O::StonesSilent) Stones();
        for (unsigned i = 0; i < out.Rewards.size(); ++i) out.Rewards[i] = First(RewardList[i]);
        out.Hook = First(Item::Progressive_Hookshot), out.Light = First(Item::Light_Arrows);
        const auto& ways = WaysOf(Game);
        unsigned songs = 0, owls = 0;
        for (unsigned way = 0; way < std::size(Ways); ++way) {
            const bool song = Ways[way].Kind == WayKind::WarpSong, owl = Ways[way].Kind == WayKind::OwlDrop;
            if (!Ways[way].From || (!song && !owl) || (song ? songs : owls) >= (song ? 6U : 2U)) continue;
            auto& to = song ? out.Songs[songs++] : out.Owls[owls++];
            to = Beyond(Game, Game.Leads[ways.Exit[way]], Usual);
        }
        constexpr const char* family[] = {"Kak 10 Gold Skulltula Reward", "Kak 20 Gold Skulltula Reward", "Kak 30 Gold Skulltula Reward",
            "Kak 40 Gold Skulltula Reward", "Kak 50 Gold Skulltula Reward", "Kak 100 Gold Skulltula Reward"};
        for (unsigned i = 0; i < std::size(family); ++i) out.Family[i] = Held(family[i]);
        out.Frogs = Held("ZR Frogs Ocarina Game"), out.Poes = Held("Market 10 Big Poes");
        out.Skull = Held("Deku Theater Skull Mask"), out.Truth = Held("Deku Theater Mask of Truth");
        for (unsigned i = 0; i < out.Sales.size(); ++i) out.Sales[i] = Held(Merchants[i].Place);
        for (unsigned way = 0; way < std::size(Ways); ++way) {
            if (!Ways[way].From || ways.Exit[way] >= MaxExits) continue;
            const auto kind = Ways[way].Kind;
            const unsigned to = Game.Leads[ways.Exit[way]], into = Game.Rules->Regions[to].Area, from = Usual[ways.Owner[ways.Exit[way]]];
            const bool lair = std::string_view(Names[Game.Rules->Regions[to].Name]).find(" Boss Room") != std::string_view::npos;
            if ((kind == WayKind::Dungeon || kind == WayKind::DungeonSpecial) && into >= FirstDungeon && from < FirstDungeon) out.Doors[into - FirstDungeon] = uint8_t(from);
            if (lair && from >= FirstDungeon) out.Lairs[from - FirstDungeon] = Beyond(Game, to, Usual);
        }
        return std::move(out);
    }

private:
    const O::Values Rules;
    const uint32_t Seed;
    const Detours Turns;
    const bool Plainly;
    const std::array<uint8_t, MaxRegions> Where, Usual;     // The area of each region, with and without the shuffled ways
    Dice Luck;
    std::set<unsigned> used;                // Places, areas and ways which have been told
    std::vector<unsigned> free;             // Stones without a hint, in the order in which they get one
    std::vector<uint16_t> needed;
    bool counted = false;
    unsigned temples = 0, waste = 0;        // How many dungeons two of the topics have told of
    Tellings out;

    std::string Thing(uint16_t item) const { return "<r" + (Plainly ? Clear(item) : Veiled(item)) + ">"; }
    std::string Land(unsigned area, char ink = 'l') const { return std::string("<") + ink + (Plainly ? Lands(area) : VeiledLands(area)) + ">"; }
    static std::string Say(std::string text) { return "They say that " + std::move(text) + "."; }

    // On as many stones as the topic asks for. Link must be able to hear each without
    // the item which the hint is about.
    bool Put(Topic about, std::string text, unsigned place = MaxPlaces) {
        const unsigned copies = Spreads[Rules[O::HintSpread]].Copies[about];
        if (!copies || free.empty()) return false;
        std::vector<unsigned> at;
        const bool strict = place < MaxPlaces && Items[Game.Holds[place]].Advances;
        const Search found = strict ? Without(place) : Whole;
        for (auto stone : free) if (at.size() < copies && Hears(found, stone)) at.push_back(stone);
        for (auto stone : at) {
            out.Stones[stone] = {about, text, uint16_t(place)};
            free.erase(std::find(free.begin(), free.end(), stone));
        }
        return !at.empty();
    }

    bool TellSpot(const Spot& spot, Topic about) {
        for (auto place : Open) {
            if (std::strcmp(Game.Name(place), spot.Place)) continue;
            if (used.contains(place) || !Put(about, Say(std::string(Plainly ? spot.Clear : spot.Veiled) + " " + Thing(Game.Holds[place])), place)) return false;
            used.insert(place);
            return true;
        }
        return false;
    }
    bool TellSpots(Told kind, Topic about) {
        std::vector<const Spot*> list;
        for (const auto& spot : Spots) if (spot.Kind == kind) list.push_back(&spot);
        Luck.Mix(list);
        for (const auto* spot : list) if (TellSpot(*spot, about)) return true;
        return false;
    }
    bool TellWay() {
        auto list = Needed();
        Luck.Mix(list);
        for (auto place : list) {
            const unsigned area = AreaOf(place);
            if (used.contains(place) || (area >= FirstDungeon && temples >= 2)) continue;
            if (!Put(OnWay, Say(Land(area) + " is on the way of the hero"), place)) continue;
            used.insert(place);
            temples += area >= FirstDungeon;
            return true;
        }
        return false;
    }
    bool TellFoolish() {
        std::array<unsigned, std::size(AreaNames)> size{};
        std::array<bool, std::size(AreaNames)> useful{};
        for (auto place : Open) ++size[AreaOf(place)], useful[AreaOf(place)] |= Matters(place);
        for (auto place : Needed()) useful[AreaOf(place)] = true;
        std::vector<unsigned> list;
        for (unsigned area = 2; area < size.size(); ++area)
            if (!useful[area] && !used.contains(MaxPlaces + area) && !(area >= FirstDungeon && waste)) list.insert(list.end(), size[area], area);
        if (list.empty()) return false;
        const unsigned area = list[Luck.Below(unsigned(list.size()))];
        if (!Put(OnFoolish, Say("searching " + Land(area, 'p') + " is a foolish choice"))) return false;
        used.insert(MaxPlaces + area);
        waste += area >= FirstDungeon;
        return true;
    }
    bool TellItem(Topic about) {
        std::vector<uint16_t> list;
        for (auto place : Open) if (!used.contains(place) && AreaOf(place) > 1 && (about == OnAnything ? Items[Game.Holds[place]].Home != AreaOf(place) : Matters(place))) list.push_back(place);
        Luck.Mix(list);
        for (auto place : list) {
            if (!Put(about, Say(Land(AreaOf(place)) + " holds " + Thing(Game.Holds[place])), place)) continue;
            used.insert(place);
            return true;
        }
        return false;
    }
    bool TellEntrance() {
        const auto& ways = WaysOf(Game);
        std::vector<unsigned> list;
        for (unsigned i = 0; i < Turns.size(); ++i) {
            const auto way = Turns[i].Way;
            const auto kind = Ways[way].Kind;
            const bool worth = kind == WayKind::Dungeon || kind == WayKind::DungeonSpecial || kind == WayKind::Interior || kind == WayKind::SpecialInterior ||
                               kind == WayKind::ChildBoss || kind == WayKind::AdultBoss || kind == WayKind::SpecialBoss;
            if (worth && way % 2 == 0 && !used.contains(0x10000U + way)) list.push_back(i);
        }
        if (list.empty()) return false;
        const auto& turn = Turns[list[Luck.Below(unsigned(list.size()))]];
        used.insert(0x10000U + turn.Way);
        return Put(OnEntrance, Say("the way to <g" + Beyond(Game, ways.To[turn.Way], Usual) + "> leads to <l" + Beyond(Game, ways.To[turn.As], Usual) + ">"));
    }
    // What a shuffled place holds, by its name in the rules
    std::string Held(const char* name) const {
        for (auto place : Open) if (!std::strcmp(Game.Name(place), name)) return "<r" + Clear(Game.Holds[place]) + ">";
        return {};
    }
    std::string Nothing() { return Idle[Luck.Below(unsigned(std::size(Idle)))]; }

    void TellTrials() {
        const auto goals = O::GoalsOf(Rules, Seed);
        const unsigned many = unsigned(std::popcount(unsigned(goals.Trials))), all = unsigned(std::size(O::TrialNames));
        if (!many) return void(Put(OnTrials, Say("<pGanon's Castle> stands without its barriers")));
        if (many == all) return void(Put(OnTrials, Say("<pall six barriers> guard Ganon's Tower")));
        // Whichever are fewer: those which are up, or those which are not
        for (unsigned i = 0; i < all; ++i) {
            const bool up = (goals.Trials >> i) & 1;
            if (up == (many <= all / 2))
                (void)Put(OnTrials, Say((up ? "the <p" : "the <y") + std::string(O::TrialNames[i]) + (up ? " barrier> guards Ganon's Tower" : " barrier> has been broken")));
        }
    }
    void Stones() {
        for (unsigned i = 0; i < StoneCount; ++i) if (Hears(Whole, i)) free.push_back(i);
        Luck.Mix(free);
        const unsigned kind = Rules[O::HintSpread];
        const auto& spread = Spreads[kind];
        if (spread.Copies[OnTrials] && Rules[O::TrialsRandom]) TellTrials();
        if (spread.Copies[OnAlways]) for (const auto& spot : Spots) if (spot.Kind == AlwaysTold) (void)TellSpot(spot, OnAlways);
        if (kind == O::SpreadTournament) {
            for (unsigned i = 0; i < 5; ++i) (void)TellWay();
            for (unsigned i = 0; i < 3; ++i) (void)TellFoolish();
            for (unsigned i = 0; i < 4; ++i) {
                const unsigned pick = Luck.Below(3);
                (void)(TellSpots(Told(SongTold + pick), Topic(OnSong + pick)) || TellSpots(OutsideTold, OnOutside) || TellSpots(DungeonTold, OnDungeon));
            }
        }
        auto weight = spread.Weight;
        while (!free.empty()) {
            unsigned all = 0, topic = 0;
            for (auto w : weight) all += w;
            if (!all) {
                // Nothing true is left to tell.
                out.Stones[free.back()] = {OnNothing, Nothing()};
                free.pop_back();
                continue;
            }
            for (unsigned at = Luck.Below(all); at >= weight[topic]; ++topic) at -= weight[topic];
            const bool told = topic == OnWay ? TellWay() : topic == OnFoolish ? TellFoolish() : topic == OnItem || topic == OnAnything ? TellItem(Topic(topic)) :
                topic == OnSong ? TellSpots(SongTold, OnSong) : topic == OnOutside ? TellSpots(OutsideTold, OnOutside) :
                topic == OnDungeon ? TellSpots(DungeonTold, OnDungeon) : topic == OnEntrance ? TellEntrance() : Put(OnNothing, Nothing());
            if (!told) weight[topic] = 0;
        }
        // Nobody can hear the others. They say nothing which is false, either.
        for (auto& stone : out.Stones) if (stone.Text.empty()) stone.Text = Nothing();
    }
    // The area where Link first can find one, or 1 if he starts with it
    uint8_t First(uint16_t item) const {
        if (Game.Start[item]) return 1;
        unsigned best = 0, sphere = ~0U;
        for (unsigned i = 0; i < Game.Rules->PlaceCount; ++i)
            if (Game.Holds[i] == item && Whole.Sphere[i] && Whole.Sphere[i] < sphere) best = AreaOf(i), sphere = Whole.Sphere[i];
        // One out of reach is better than none.
        for (unsigned i = 0; !best && i < Game.Rules->PlaceCount; ++i) if (Game.Holds[i] == item) best = AreaOf(i);
        return uint8_t(best);
    }
};

// ---- Other texts of the game ----

// The game's number of a dungeon as one of the rules' areas, or 0
constexpr unsigned AreaOfDungeon(unsigned dungeon) {
    constexpr uint8_t areas[] = {26, 27, 28, 32, 33, 34, 35, 36, 29, 30, 0, 31, 0, 37};
    return dungeon < std::size(areas) ? areas[dungeon] : 0U;
}
// What a dungeon's map or compass tells beyond its own use
inline std::string Guide(const Tellings& told, const O::Values& rules, unsigned dungeon, bool compass) {
    const unsigned area = AreaOfDungeon(dungeon);
    if (!area) return {};
    if (!compass) {
        if (!rules.Has(O::GuideHints, O::MapPlace) || !rules[O::DungeonDoors] || !told.Doors[area - FirstDungeon]) return {};
        return "Its entrance is in <l" + Lands(told.Doors[area - FirstDungeon]) + ">.";
    }
    std::string out;
    if (const auto& lair = told.Lairs[area - FirstDungeon]; rules.Has(O::GuideHints, O::CompassBoss) && rules[O::BossDoors] && lair.size())
        out += "Its last door leads to <l" + lair + ">.";
    if (rules.Has(O::GuideHints, O::CompassReward))
        for (unsigned i = 0; i < told.Rewards.size(); ++i)
            if (told.Rewards[i] == area) out += std::string("It holds the <y") + O::RewardItems[i] + ">.";
    return out;
}
// Where a thing is. With Link from the start it is "with you".
inline std::string Found(unsigned area) { return area == 1 ? "<lwith you>" : "in <l" + Lands(area) + ">"; }
inline std::string Asked(const O::Goal& goal) {
    const unsigned n = goal.Count;
    const auto many = [&](const char* one, const char* more) { return "<y" + (n == 1 ? std::string("one ") + one : std::to_string(n) + " " + more) + ">"; };
    switch (goal.What) {
    case O::Needs::Stones: return many("Spiritual Stone", "Spiritual Stones");
    case O::Needs::Medallions: return many("Medallion", "Medallions");
    case O::Needs::Rewards: return many("Spiritual Stone or Medallion", "Spiritual Stones and Medallions");
    case O::Needs::Tokens: return many("Gold Skulltula Token", "Gold Skulltula Tokens");
    case O::Needs::Hearts: return many("heart", "hearts");
    case O::Needs::Triforces: return many("Triforce Piece", "Triforce Pieces");
    default: return {};
    }
}
// The Temple of Time's altar, as a child and as an adult reads it
inline std::string Altar(const Tellings& told, const O::Values& rules, uint32_t seed, bool adult) {
    std::string out;
    if (!rules.Has(O::GuideHints, O::CompassReward)) {
        unsigned row = 0;
        for (unsigned i = adult ? 3 : 0; i < (adult ? 9U : 3U); ++i) {
            constexpr char inks[] = {'g', 'r', 'b', 'y', 'g', 'r', 'b', 'p', 'y'};
            if (out.size()) out += row % 2 ? "\n" : "\f";
            out += std::string("The <") + inks[i] + O::RewardItems[i] + "> is " + Found(told.Rewards[i]) + ".";
            ++row;
        }
    }
    const auto goals = O::GoalsOf(rules, seed);
    const auto add = [&](const std::string& text) { out += (out.empty() ? "" : "\f") + text; };
    if (!adult) {
        constexpr const char* doors[] = {"The <lDoor of Time> is open to all.", "The <lDoor of Time> opens for the <lSong of Time>.",
            "The <lDoor of Time> opens for the <lSong of Time>, played on the <lOcarina of Time>.", "The <lDoor of Time> opens for three <gSpiritual Stones>.",
            "The <lDoor of Time> opens for three <gSpiritual Stones> and the <lSong of Time>.",
            "The <lDoor of Time> opens for three <gSpiritual Stones> and the <lSong of Time>, played on the <lOcarina of Time>."};
        add(doors[rules[O::DoorOfTime]]);
        return out;
    }
    const auto& bridge = goals.Bridge;
    add(bridge.What == O::Needs::Nothing ? "The <yrainbow bridge> already stands." :
        bridge.What == O::Needs::Native ? "The <yrainbow bridge> appears for the <pShadow> and <ySpirit Medallions> and the <yLight Arrows>." :
        "The <yrainbow bridge> appears for " + Asked(bridge) + ".");
    if (goals.Key.What != O::Needs::Native) {
        if (const auto asked = Asked(goals.Key); asked.size())
            add(goals.Key.What == O::Needs::Triforces ? "Bring " + asked + " together, and evil falls." : "The way to <revil's king> opens for " + asked + ".");
    }
    return out;
}
// The message for one of the game's texts, or nothing if it stays as it is. Who is
// the number of the stone or of the member of the family who speaks.
// What a Gossip Stone is for Link without the mask: Navi's remark, or the older line which the game kept
constexpr bool Unmasked(unsigned text) { return text == 0x1b1 || text == 0x2053; }
struct Asking { unsigned Text = 0, Who = 0, Grotto = 0; };
inline std::string Answer(const Tellings& told, const Layout& layout, uint32_t seed, const Asking& asking) {
    const auto& rules = layout.Rules;
    const auto misc = [&](unsigned k) { return rules.Has(O::OtherHints, k); };
    const unsigned text = asking.Text;
    if (asking.Who && (Unmasked(text) || (text > 0x400 && text <= 0x420))) {
        const auto& map = layout.Mq ? MqMap : NormalMap;
        for (unsigned i = 0; i < StoneCount; ++i)
            if (map.Stones[i].Text == asking.Who && (asking.Who != 0x18 || map.Stones[i].Grotto == asking.Grotto)) return told.Stones[i].Text.empty() ? "" : Message(told.Stones[i].Text);
        return rules[O::StoneHints] == O::StonesSilent ? std::string() : Message(Idle[(seed + asking.Grotto) % std::size(Idle)]);
    }
    if ((text == 0x7040 || text == 0x7088) && misc(O::HintAltar)) return Message(Altar(told, rules, seed, text == 0x7088));
    if (text == 0x5003 && misc(O::HintDiary) && told.Hook)
        return Message(told.Hook == 1 ? std::string("Whoever reads this: my stretching, shrinking <rkeepsake> is <lwith you> already. Take good care of it!") :
                                        "Whoever reads this: my stretching, shrinking <rkeepsake> is no longer here. Look for it in <l" + Lands(told.Hook) + ">.");
    if (text == 0x70cc && misc(O::HintGanondorf) && told.Light)
        return "" + Message(told.Light == 1 ? std::string("So you carry the <yLight Arrows>. They will not save you!") :
                                                     "Where are your <yLight Arrows>? Did you leave them in <l" + Lands(told.Light) + ">?");
    if (text >= 0x88d && text <= 0x892 && rules[O::WarpSongs])
        return Message("<gWarp to " + (misc(O::HintWarps) ? told.Songs[text - 0x88d] : std::string("a mysterious place")) + "?>", "OK", "No");
    if ((text == 0x4003 || text == 0x4004 || text == 0x3063) && rules[O::OwlDrops])
        return Message("Hoo hoot! I am on my way to <l" + (misc(O::HintWarps) ? told.Owls[text == 0x3063] : std::string("a mysterious place")) +
                       ">. If you want to come along, hold on to my talons!");
    if ((text == 0x25 || text == 0x26 || text == 0x27) && asking.Who) {
        const unsigned at = asking.Who == 100 ? 5 : asking.Who / 10 - 1;
        if (at < told.Family.size() && misc(O::HintTokens + at) && told.Family[at].size())
            return Message("The spiders' curse did this to us... Destroy <y" + std::to_string(asking.Who) + " Gold Skulltulas>, and I will give you " + told.Family[at] + ".");
    }
    if (text == 0x22e && misc(O::HintFrogs) && told.Frogs.size())
        return Message("Some frogs look at you from the water. Whoever knows <gall of their favourite songs> earns " + told.Frogs + ".");
    if (text == 0x70f5 && misc(O::HintPoes) && told.Poes.size())
        return Message("Hey, young man. I buy <rPoes>. Fill your card with points, and I will give you " + told.Poes +
                       "!Your card now has <p >points. Heh heh heh!");
    if (text == 0x344) {
        std::string out;
        if (misc(O::HintSkull) && told.Skull.size()) out += "Show us the <gSkull Mask> and win " + told.Skull + "!";
        if (misc(O::HintTruth) && told.Truth.size()) out += "Show us the <gMask of Truth> and win " + told.Truth + "!";
        return out.empty() ? out : Message("<gForest Stage>" + out);
    }
    for (unsigned i = 0; i < std::size(Merchants); ++i)
        if (text == Merchants[i].Text && misc(O::HintMerchants) && told.Sales[i].size())
            return Message(std::string(Merchants[i].Says) + "How about " + told.Sales[i] + " for <r" + std::to_string(Merchants[i].Price) + " Rupees>?", Merchants[i].Yes, Merchants[i].No);
    return {};
}

// A game's hints. The same every time for the same record.
inline Tellings Tell(Layout layout, uint32_t seed, const Placement& items) {
    (void)ResolveStarting(layout, seed);
    return Teller(layout, seed, items).Tell();
}

} // namespace Oot3dA32Window::Randomizer::Hints
