// The spoiler log tells the truth about the game which was made, names every place once,
// and its way to win is one which the logic accepts.
#include "../oot3d_vr_randomizer_spoiler.h"
#include <cassert>
#include <cstdio>
#include <set>
using namespace Oot3dA32Window::Randomizer;
namespace O = Settings;
namespace L = Logic;

namespace {
unsigned made = 0;

void Try(O::Values rules, uint32_t seed, bool mq) {
    Layout layout{mq, 0};
    layout.Rules = rules;
    Placement items;
    assert(O::Valid(rules));
    if (!L::Arrange(layout, seed, items)) return void(std::printf("%s seed %u: no arrangement\n", mq ? "Master Quest" : "Normal", seed));
    ++made;
    const auto text = Spoiler::Json(layout, seed, items);
    const auto game = L::Restore(layout, seed, items);
    const auto at = text.find("\n  \"locations\": {"), end = text.find("\n  }", at);
    assert(at != std::string::npos && end != std::string::npos);
    unsigned lines = 0;
    for (auto i = text.find('\n', at + 1); i < end; i = text.find('\n', i + 1)) ++lines;
    assert(lines == items.Entries.size());
    for (const auto& entry : items.Entries) {
        const auto place = L::PlaceCoded(*game.Rules, entry.Place);
        const auto name = std::string("\n    \"") + game.Name(place) + "\": ";
        const auto found = text.find(name, at);
        assert(found != std::string::npos && found < end && text.find(name, found + 1) >= end);
        const auto said = text.substr(found + name.size(), text.find('\n', found + 1) - found - name.size());
        const auto item = std::string("\"") + L::Names[L::ItemNames[game.Holds[place]]] + "\"";
        assert(said.starts_with(item) || said.starts_with("{\"item\": " + item + ", \"price\": "));
    }
    // Only what is on the way to win, and the game is won with it. Nothing on it can go.
    auto less = game;
    std::set<unsigned> needed;
    const L::Search all(game);
    for (const auto& stop : Spoiler::Playthrough(game, all, 0)) needed.insert(stop.Place);
    assert(!needed.empty());
    for (unsigned i = 0; i < less.Rules->PlaceCount; ++i)
        if (less.Rules->Places[i].Check != 1 && L::Items[less.Holds[i]].Advances && !needed.contains(i)) less.Holds[i] = L::Item::None;
    assert(L::Search(less).Won());
    for (const auto place : needed) {
        auto fewer = less;
        fewer.Holds[place] = L::Item::None;
        assert(!L::Search(fewer).Won());
    }
    std::printf("%s seed %u: %zu places, %zu steps, %zu bytes\n", mq ? "Master Quest" : "Normal", seed, items.Entries.size(), needed.size(), text.size());
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const auto usual = O::Defaults();
    auto much = usual;
    much.Set(O::Shops, 3).Set(O::StoneHints, 1).Set(O::DungeonDoors, 1).Set(O::RandomPoes, 1).Set(O::Tokensanity, 3);
    for (const bool mq : {false, true}) for (uint32_t seed = 1; seed <= 2; ++seed) Try(usual, seed, mq), Try(much, seed, mq);
    assert(made >= 6);
    Layout plain{false, 0};
    plain.Rules = usual;
    assert(Spoiler::Changes(plain).empty());
    plain.Rules.Set(O::SkipRace, 1).Set(O::Cuccos, 3).Set(O::EmptyMode, O::EmptyChosen).Switch(O::EmptyDungeons, 2, true);
    const auto changes = Spoiler::Changes(plain);
    assert(changes.size() == 4 && std::any_of(changes.begin(), changes.end(), [](const auto& c) { return c.Value == "3"; }));
    assert(Spoiler::Plain("They say that <gDeath Mountain> holds <rthe Bow>.") == "They say that Death Mountain holds the Bow.");
    // Into its own folder, and again over itself
    Placement items;
    assert(L::Arrange(plain, 9, items));
    for (unsigned i = 0; i < 2; ++i) {
        const auto name = Spoiler::Write(".", 1, plain, 9, items);
        assert(name == "seed_9_file_2.json" && std::filesystem::file_size(Spoiler::Folder(".") / name) == Spoiler::Json(plain, 9, items).size());
    }
    std::puts("Spoiler log passed.");
}
