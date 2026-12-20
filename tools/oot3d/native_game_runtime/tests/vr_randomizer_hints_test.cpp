// The hints of many seeds: each has to be true, be heard in time, and fit its box.
// vr_randomizer_hints_test [seeds] [show]
#include "../oot3d_vr_randomizer_hints.h"
#include "../oot3d_vr_randomizer_menu.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <map>

using namespace Oot3dA32Window::Randomizer;
using namespace Hints;

namespace {
std::map<std::string, unsigned> topics;

// A message with its codes as marks
std::string Readable(const std::string& message) {
    std::string out;
    for (std::size_t i = 0; i < message.size(); ++i) {
        if (message[i] != 0x7f) out += message[i];
        else if (const char code = message[++i]; code == 0x1c) out += " / ";
        else if (code == 0x01) out += " ||";
        else if (code == 0x1a) out += "[choice]", i += 4;
        else if (code == 0x1d || code == 0x18) ++i;
    }
    return out;
}
// No line may be too wide and no box too long.
void Checks(const std::string& message, bool one = false) {
    if (message.empty()) return;
    std::string row;
    unsigned lines = 1;
    for (std::size_t i = 0; i < message.size(); ++i) {
        if (message[i] != 0x7f) {
            row += message[i];
            continue;
        }
        const char code = message[++i];
        if (code == 0x1d || code == 0x18) ++i;
        else if (code == 0x1a) i += 4, assert(lines == 3);
        else if (code != 0x19) {
            assert(WidthOf(row) <= BoxWidth);
            row.clear();
            if (code == 0x1c) ++lines;
            else if (code == 0x01) lines = 0, assert(!one);
            else assert(code == 0 && i + 1 == message.size());
            assert(lines <= BoxLines);
        }
    }
    assert(row.empty() && message.size() < 1500);
}
void Fits(const std::string& text) { Checks(Message(text)); }

void One(const Layout& layout, uint32_t seed, bool show) {
    Placement items;
    if (!Logic::Accept(layout, seed, items)) return;
    auto resolved = layout;
    assert(ResolveStarting(resolved, seed));
    const auto told = Tell(layout, seed, items);
    Teller check(resolved, seed, items);
    const auto& rules = layout.Rules;
    const unsigned how = rules[O::StoneHints];
    std::map<std::string, unsigned> copies;
    std::set<unsigned> about;
    unsigned silent = 0;
    for (unsigned i = 0; i < StoneCount; ++i) {
        const auto& hint = told.Stones[i];
        silent += hint.Text.empty();
        if (hint.Text.empty()) {
            assert(how == O::StonesSilent);
            continue;
        }
        assert(how != O::StonesSilent && (hint.About == OnNothing || check.Hears(check.Whole, i)));
        Fits(hint.Text);
        ++topics[TopicNames[hint.About]];
        if (hint.About != OnNothing) ++copies[hint.Text];
        const auto plain = Plain(hint.Text);
        if (show) std::printf("  %-36s %-16s %s\n", Names[check.Game.Rules->Stones[i].Name], TopicNames[hint.About], plain.c_str());
        if (hint.Place == MaxPlaces) {
            if (hint.About != OnFoolish) continue;
            // Nothing which can matter lies in an area that is called foolish.
            bool named = false;
            for (unsigned area = 2; area < std::size(AreaNames); ++area) {
                if (plain != "They say that searching " + (rules[O::ClearHints] ? Lands(area) : VeiledLands(area)) + " is a foolish choice.") continue;
                named = true;
                for (auto place : check.Open) assert(check.AreaOf(place) != area || !check.Matters(place));
                for (auto place : check.Needed()) assert(check.AreaOf(place) != area);
            }
            assert(named);
            continue;
        }
        about.insert(hint.Place);
        const auto held = check.Game.Holds[hint.Place];
        // It tells what is really there, and Link hears it without having it.
        if (hint.About == OnWay) assert(!check.Without(hint.Place).Won() && hint.Text.find(rules[O::ClearHints] ? Lands(check.AreaOf(hint.Place)) : VeiledLands(check.AreaOf(hint.Place))) != std::string::npos);
        else assert(plain.find(rules[O::ClearHints] ? Clear(held) : Veiled(held)) != std::string::npos);
        if (Items[held].Advances) assert(check.Hears(check.Without(hint.Place), i));
    }
    for (const auto& [text, n] : copies) assert(n <= 4);
    for (unsigned i = 0; i < told.Rewards.size(); ++i) {
        bool there = told.Rewards[i] == 1;
        for (unsigned p = 0; p < check.Game.Rules->PlaceCount; ++p)
            there |= check.Game.Holds[p] == RewardList[i] && check.AreaOf(p) == told.Rewards[i];
        assert(there);
    }
    assert(told.Hook && told.Light);
    for (const auto& to : told.Songs) assert(!to.empty());
    for (const auto& to : told.Owls) assert(!to.empty());
    // Every other text, with every list on
    auto all = resolved;
    for (unsigned k = 0; k < std::size(O::OtherHintNames); ++k) all.Rules.Switch(O::OtherHints, k, true);
    for (unsigned k = 0; k < std::size(O::GuideHintNames); ++k) all.Rules.Switch(O::GuideHints, k, true);
    const auto say = [&](Asking asking, const Layout& by, bool one = false) {
        const auto message = Answer(told, by, seed, asking);
        Checks(message, one);
        if (show) std::printf("  %03x/%u: %s\n", asking.Text, asking.Who, Readable(message).c_str());
        return message;
    };
    for (unsigned text : {0x7040, 0x7088}) assert(say({text}, resolved) != say({text}, all));
    assert(say({0x5003}, resolved).empty() && !say({0x5003}, all).empty() && !say({0x70cc}, all, true).empty());
    for (unsigned text = 0x88d; text <= 0x892; ++text) assert(say({text}, all).empty() == !rules[O::WarpSongs]);
    for (unsigned text : {0x4003, 0x4004, 0x3063}) assert(say({text}, all).empty() == !rules[O::OwlDrops]);
    for (unsigned who : {10, 20, 30, 40, 50, 100}) assert(say({0x25, who}, resolved).empty()), (void)say({0x25, who}, all);
    for (unsigned text : {0x22e, 0x70f5, 0x344, 0x304f, 0x6077, 0x500c, 0x405e}) assert(say({text}, resolved).empty()), (void)say({text}, all);
    for (unsigned i = 0; i < StoneCount; ++i) {
        const auto& stone = check.Game.Rules->Stones[i];
        const auto message = Answer(told, resolved, seed, {0x400U + stone.Text, stone.Text, stone.Grotto});
        assert(message == (told.Stones[i].Text.empty() ? "" : Message(told.Stones[i].Text)));
    }
    for (unsigned dungeon = 0; dungeon < 14; ++dungeon)
        for (bool compass : {false, true}) {
            const auto more = Guide(told, all.Rules, dungeon, compass);
            if (more.empty()) continue;
            Fits(more);
            if (show) std::printf("  %s %u: %s\n", compass ? "compass" : "map", dungeon, Plain(more).c_str());
        }
    // The same again
    const auto again = Tell(layout, seed, items);
    for (unsigned i = 0; i < StoneCount; ++i) assert(again.Stones[i].Text == told.Stones[i].Text);
    if (show) {
        std::printf("  songs:");
        for (const auto& to : told.Songs) std::printf(" %s;", to.c_str());
        std::printf(" owls: %s; %s. hookshot %s, light %s, %u silent\n", told.Owls[0].c_str(), told.Owls[1].c_str(), Lands(told.Hook).c_str(), Lands(told.Light).c_str(), silent);
    }
}
} // namespace

int main(int argc, char** argv) {
    const unsigned seeds = argc > 1 ? unsigned(std::atoi(argv[1])) : 3;
    const bool show = argc > 2;
    // Every place in the table is in one of the quests.
    for (const auto& spot : Spots) {
        bool known = false;
        for (bool mq : {false, true}) {
            const World world(mq);
            for (unsigned i = 0; i < world.Rules->PlaceCount; ++i) known |= !std::strcmp(world.Name(i), spot.Place);
        }
        if (!known) std::printf("No such place: %s\n", spot.Place);
        assert(known);
    }
    for (const char* text : Idle) Fits(text);
    for (unsigned item = 1; item < Item::Count_; ++item) {
        if (Items[item].Code == 0xffff) continue;
        for (const auto& name : {Clear(uint16_t(item)), Veiled(uint16_t(item))}) {
            assert(!name.empty() && name.find("Progressive") == std::string::npos && name.find("Buy ") == std::string::npos);
            Fits("They say that <lthe Gerudo Training Ground> holds <r" + name + ">.");
        }
        if (show) std::printf("%s | %s\n", Clear(uint16_t(item)).c_str(), Veiled(uint16_t(item)).c_str());
    }
    for (unsigned area = 1; show && area < std::size(AreaNames); ++area) std::printf("%s | %s\n", Lands(area).c_str(), VeiledLands(area).c_str());
    for (bool mq : {false, true})
        for (unsigned kind = 0; kind < std::size(O::SpreadChoices); ++kind)
            for (uint32_t seed = 1; seed <= seeds; ++seed) {
                auto l = Pages::NewGame(mq);
                l.Rules.Set(O::HintSpread, kind);
                l.Rules.Set(O::ClearHints, seed % 2);
                if (seed % 3 == 0) l.Rules.Set(O::StoneHints, seed % 2 ? O::StonesMask : O::StonesAgony);
                if (seed % 3 == 0) l.Rules.Set(O::ChildTrades, 0);
                if (seed % 3 == 1 && kind != O::SpreadUseless) {
                    l.Rules.Set(O::DungeonDoors, 1), l.Rules.Set(O::Interiors, 2), l.Rules.Set(O::WarpSongs, 1), l.Rules.Set(O::OwlDrops, 1);
                    l.Rules.Set(O::TrialsRandom, 1), l.Rules.Set(O::Cows, 1);
                }
                if (show) std::printf("%s, %s, seed %u\n", mq ? "Master Quest" : "Normal", O::SpreadChoices[kind], seed);
                One(l, seed, show);
            }
    for (const auto& [topic, n] : topics) std::printf("%s %u, ", topic.c_str(), n);
    std::puts("\nHints passed.");
}
