// The spoiler log: what a seed asks for, one way to win it and where everything is, as
// JSON with the names and the layout of the reference's own log. It is written only when
// the player asks for it, into a folder of its own beside the saves, and nothing in the
// game ever reads it.
#pragma once
#include "oot3d_vr_randomizer_code.h"
#include "oot3d_vr_randomizer_hints.h"
#include "oot3d_vr_randomizer_melodies.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace Oot3dA32Window::Randomizer::Spoiler {
namespace O = Settings;

// One way to win, without what could be left out. A shuffled item takes the place of
// others only where the game can still be won without them. With chosen doors it may
// name fewer small keys than Link will use.
struct Stop { unsigned Sphere, Place; const char* Item; };
inline std::vector<Stop> Playthrough(Logic::World world, const Logic::Search& all, uint32_t doors) {
    std::vector<Stop> stops;
    if (!all.Won()) return stops;
    const auto& map = *world.Rules;
    std::vector<unsigned> order;
    for (unsigned i = 0; i < map.PlaceCount; ++i)
        if (map.Places[i].Check != 1 && Logic::Items[world.Holds[i]].Advances && all.Has(i)) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](unsigned a, unsigned b) { return all.Sphere[a] > all.Sphere[b]; });
    for (unsigned i : order) {
        const auto item = std::exchange(world.Holds[i], uint16_t(Logic::Item::None));
        if (!Logic::Search(world, doors).Won()) world.Holds[i] = item;
    }
    const Logic::Search found(world, doors);
    for (unsigned i : order)
        if (world.Holds[i]) stops.push_back({found.Sphere[i], i, Logic::Names[Logic::ItemNames[world.Holds[i]]]});
    std::stable_sort(stops.begin(), stops.end(), [](const Stop& a, const Stop& b) { return a.Sphere < b.Sphere; });
    return stops;
}

constexpr const char* GoalNames[] = {"nothing", "as in the game", "stones", "medallions", "dungeon rewards", "Gold Skulltula Tokens",
                                     "hearts", "Triforce Pieces", "its own place", "an item"};
inline std::string GoalText(const O::Goal& goal) {
    return (goal.Count ? std::to_string(goal.Count) + " " : std::string()) + GoalNames[unsigned(goal.What)];
}

// A setting's value in words
inline std::string Chosen(const O::Values& rules, O::Field field) {
    const auto& row = O::Rows[field];
    if (!row.List()) return O::Shown(rules, field);
    std::string text;
    for (unsigned k = 0; k < row.Count; ++k) if (rules.Has(field, k)) text += (text.empty() ? "" : ", ") + std::string(row.Choices[k]);
    return text.empty() ? "None" : text;
}
// The settings in which these rules differ from what a new game starts with
struct Change { const char* Label; std::string Value; };
inline std::vector<Change> Changes(const Layout& l) {
    std::vector<Change> changes;
    const auto usual = O::Defaults();
    for (unsigned i = 0; i < O::FieldCount; ++i) {
        const auto field = O::Field(i);
        if (!l.Rules.Full() && field >= O::FirstPoolField && field <= O::LastPoolField) continue;
        if (auto value = Chosen(l.Rules, field); value != Chosen(usual, field)) changes.push_back({O::Rows[i].Label, std::move(value)});
    }
    return changes;
}

// What was said with colours
inline std::string Plain(std::string_view text) {
    std::string plain;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '<') ++i;
        else if (text[i] != '>') plain += text[i];
    }
    return plain;
}

// Text between quotes
inline std::string Quoted(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\', out += c;
        else if (static_cast<unsigned char>(c) < 0x20) out += ' ';
        else out += c;
    }
    return out + '"';
}
// An object or a list as it grows, one entry on each line
class Block {
    std::string text, indent;
    char close;
    bool empty = true;

public:
    Block(char open, unsigned depth) : text(1, open), indent(2 * depth, ' '), close(open == '{' ? '}' : ']') {}
    void Add(std::string_view value) {
        text += (std::exchange(empty, false) ? "\n  " : ",\n  ") + indent;
        text += value;
    }
    void Add(std::string_view name, std::string_view value) { Add(Quoted(name) + ": " + std::string(value)); }
    void Say(std::string_view name, std::string_view value) { Add(name, Quoted(value)); }
    std::string Done() { return text + (empty ? "" : "\n" + indent) + close; }
};

inline std::string Json(const Layout& layout, uint32_t seed, const Placement& items) {
    using namespace Logic;
    uint16_t done = 0;
    const auto game = Restore(layout, seed, items, &done, nullptr);
    const auto& map = *game.Rules;
    const Search found(game);
    const auto names = [](const auto& list, unsigned chosen) {
        Block block('[', 1);
        for (unsigned i = 0; i < std::size(list); ++i) if (chosen & (1U << i)) block.Add(Quoted(list[i]));
        return block.Done();
    };
    const auto item = [&](unsigned place) { return std::string_view(Names[ItemNames[game.Holds[place]]]); };

    // The reference marks with a colon what is only for the reader.
    Block log('{', 0);
    log.Say(":version", "OcarinaQuest");
    log.Say(":seed", std::to_string(seed));
    log.Say(":quest", layout.Mq ? "Master Quest" : "Normal");
    log.Say(":share_code", GroupCode(ShareCode(layout, seed)));
    Block settings('{', 1);
    for (unsigned i = 0; i < O::FieldCount; ++i) {
        const auto field = O::Field(i);
        const auto& row = O::Rows[i];
        if (row.List()) {
            Block list('[', 2);
            for (unsigned k = 0; k < row.Count; ++k) if (layout.Rules.Has(field, k)) list.Add(Quoted(row.Choices[k]));
            settings.Add(row.Id, list.Done());
        } else if (row.What == O::Kind::Number) settings.Add(row.Id, std::to_string(layout.Rules.Amount(field)));
        else settings.Say(row.Id, O::Shown(layout.Rules, field));
    }
    log.Add("settings", settings.Done());

    // What the seed made of them
    const auto goals = O::GoalsOf(layout.Rules, seed);
    const auto counts = O::CountsOf(layout.Rules, seed);
    Block drawn('{', 1);
    drawn.Say("bridge", GoalText(goals.Bridge));
    drawn.Say("shuffle_ganon_bosskey", GoalText(goals.Key));
    drawn.Add("chicken_count", std::to_string(counts.Cuccos));
    drawn.Add("big_poe_count", std::to_string(counts.Poes));
    log.Add(":goals", drawn.Done());
    Block trials('{', 1);
    for (unsigned i = 0; i < std::size(O::TrialNames); ++i) trials.Say(O::TrialNames[i], goals.Trials & (1U << i) ? "active" : "inactive");
    log.Add("trials", trials.Done());
    log.Add(":empty_dungeons", names(O::ShortcutDungeons, done));
    log.Add(":dungeon_shortcuts", names(O::ShortcutDungeons, O::ShortcutMask(layout.Rules, seed, layout.Mq)));

    Block ways('{', 1);
    for (const auto& turn : items.Turns) {
        const auto &way = Ways[turn.Way], &as = Ways[turn.As];
        ways.Add(std::string(way.From) + " -> " + way.To, "{\"region\": " + Quoted(as.To) + ", \"from\": " + Quoted(as.From) + "}");
    }
    log.Add("entrances", ways.Done());

    Block songs('{', 1);
    const auto tunes = Melodies::Draw(layout.Rules, seed);
    for (unsigned i = 0; i < Melodies::Songs; ++i) if (!tunes.Of[i].empty()) songs.Say(Melodies::Names[i], Melodies::Written(tunes.Of[i]));
    if (!tunes.Frogs.empty()) songs.Say("Frogs Ocarina Game", Melodies::Written(tunes.Frogs));
    log.Add("songs", songs.Done());

    const auto prices = DealsOf(layout.Rules, seed);
    Block places('{', 1), shut('[', 1);
    for (unsigned area = 0; area < std::size(AreaNames); ++area)
        for (const auto& entry : items.Entries) {
            const auto place = PlaceCoded(map, entry.Place);
            if (place >= MaxPlaces || UsualAreas(layout.Mq)[map.Places[place].Region] != area) continue;
            const int slot = map.Places[place].Kind == ShopPlace ? ShopSlot(map.Places[place].Check) : -1;
            const auto* ware = slot < 0 ? nullptr : WareOf(game.Holds[place]);
            if (slot < 0) places.Say(game.Name(place), item(place));
            else places.Add(game.Name(place), "{\"item\": " + Quoted(item(place)) + ", \"price\": " +
                                                  std::to_string(ware ? int(ware->Price) : int(prices[unsigned(slot)])) + "}");
            if (layout.Shut.Has(entry.Place)) shut.Add(Quoted(game.Name(place)));
        }
    log.Add("locations", places.Done());
    log.Add(":disabled_locations", shut.Done());

    Block steps('{', 1);
    const auto way = Playthrough(game, found, 0);
    for (std::size_t i = 0; i < way.size();) {
        const auto sphere = way[i].Sphere;
        Block step('{', 2);
        for (; i < way.size() && way[i].Sphere == sphere; ++i) step.Say(game.Name(way[i].Place), way[i].Item);
        steps.Add(std::to_string(sphere), step.Done());
    }
    log.Add(":playthrough", steps.Done());

    const auto told = Hints::Tell(layout, seed, items);
    Block stones('{', 1);
    for (unsigned i = 0; i < told.Stones.size(); ++i)
        if (!told.Stones[i].Text.empty()) stones.Say(Names[map.Stones[i].Name], Plain(told.Stones[i].Text));
    log.Add("gossip_stones", stones.Done());
    return log.Done() + "\n";
}

inline std::filesystem::path Folder(const std::filesystem::path& saves) { return saves / "randomizer_spoilers"; }
// The file's name without its folder, or nothing if it could not be written
inline std::string Write(const std::filesystem::path& saves, unsigned file, const Layout& layout, uint32_t seed, const Placement& items) {
    std::error_code ec;
    std::filesystem::create_directories(Folder(saves), ec);
    const auto name = "seed_" + std::to_string(seed) + (layout.Mq ? "_master_quest" : "") + "_file_" + std::to_string(file + 1) + ".json";
    std::ofstream out(Folder(saves) / name, std::ios::binary);
    out << Json(layout, seed, items);
    out.close();
    return out ? name : std::string();
}

} // namespace Oot3dA32Window::Randomizer::Spoiler
