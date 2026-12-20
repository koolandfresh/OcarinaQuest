// The settings of oot3d_vr_randomizer_settings.h: their list, menus, records,
// share codes, what they open in the rules and the flags they set in a save.
#undef NDEBUG
#include "../oot3d_vr_randomizer_code.h"
#include "../oot3d_vr_randomizer_files.h"
#include "../oot3d_vr_randomizer_menu.h"
#include "../oot3d_vr_randomizer_presets.h"

#include <cassert>
#include <cstring>
#include <map>
#include <random>
#include <set>

using namespace Oot3dA32Window::Randomizer;
namespace O = Settings;
namespace fs = std::filesystem;

// Guest memory for the flags. Unknown addresses fail, as on the bus.
struct Bus {
    std::map<uint32_t, uint8_t> bytes;
    uint32_t refuse = 0;
    template<class T> bool Get(uint32_t at, T* v) const {
        *v = 0;
        for (unsigned i = 0; i < sizeof(T); ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            *v = T(*v | (T(it->second) << (8 * i)));
        }
        return true;
    }
    template<class T> bool Put(uint32_t at, T v) {
        if (at == refuse) return false;
        for (unsigned i = 0; i < sizeof(T); ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            it->second = uint8_t(v >> (8 * i));
        }
        return true;
    }
    bool Read8(uint32_t at, uint8_t* v) const { return Get(at, v); }
    bool Read16(uint32_t at, uint16_t* v) const { return Get(at, v); }
    bool Read32(uint32_t at, uint32_t* v) const { return Get(at, v); }
    bool Write8(uint32_t at, uint8_t v) { return Put(at, v); }
    bool Write16(uint32_t at, uint16_t v) { return Put(at, v); }
    bool Write32(uint32_t at, uint32_t v) { return Put(at, v); }
    Bus() { for (uint32_t i = 0; i < 0x1600; ++i) bytes[Gates::Save + i] = 0; }
    uint16_t Half(uint32_t offset) const { uint16_t v; assert(Read16(Gates::Save + offset, &v)); return v; }
    uint32_t Word(uint32_t offset) const { uint32_t v; assert(Read32(Gates::Save + offset, &v)); return v; }
};

// Any valid set of choices
// The generator of the earlier seeds knows no item pool
void NoPool(O::Values& v) {
    v.Set(O::Generation, 0);
    for (unsigned i = O::FirstPoolField; i <= O::LastPoolField; ++i) {
        if (O::Rows[i].List()) for (unsigned k = 0; k < O::Rows[i].Count; ++k) v.Put(O::Places[i] + k, 1, 0);
        else v.Set(O::Field(i), O::Rows[i].Native);
    }
}
Layout Early(bool mq) {
    auto l = Pages::NewGame(mq);
    NoPool(l.Rules);
    l.Pool |= DefaultPool;
    return l;
}

O::Values Any(std::mt19937& rng) {
    O::Values v;
    for (unsigned i = 0; i < O::FieldCount; ++i) {
        const auto field = O::Field(i);
        if (O::Rows[i].List()) for (unsigned k = 0; k < O::Rows[i].Count; ++k) v.Switch(field, k, rng() & 1);
        else v.Set(field, rng() % O::Rows[i].Count);
    }
    if (!v.Full()) NoPool(v);
    Layout l{false};
    l.Rules = v;
    Pages::Settle(l);
    assert(O::Valid(l.Rules));
    return l.Rules;
}

// The older words as the settings' generator wants them, with some exclusions
void Adapt(Layout& l, std::mt19937& rng) {
    if (l.Rules.Full()) {
        l.Pool &= ~EarlyItems, l.Excluded = 0;
        const auto& map = l.Mq ? Logic::MqMap : Logic::NormalMap;
        const auto places = Logic::Shuffled(l);
        for (unsigned i = rng() % 4; i-- && !places.empty();) l.Shut.Set(map.Places[places[rng() % places.size()]].Code);
    } else l.Pool |= DefaultPool;
    if (l.Excluded & ~Excludable(l)) l.Excluded = 0;
}

void List() {
    std::set<std::string> ids;
    for (const auto& row : O::Rows) {
        assert(ids.insert(row.Id).second && row.Count && (row.List() || (row.Native < row.Count && row.Default < row.Count)));
        if (row.Choices) for (unsigned i = 0; i < row.Count; ++i) assert(row.Choices[i] && *row.Choices[i]);
    }
    // Places never move. Add to this list, and change nothing in it.
    constexpr struct { O::Field Field; unsigned At; } fixed[] = {
        {O::OpenForest, 0}, {O::KakarikoGate, 2}, {O::DoorOfTime, 4}, {O::ZoraFountain, 7}, {O::GerudoFortress, 9},
        {O::ShortcutMode, 11}, {O::Shortcuts, 13}, {O::Reachable, 21}
    };
    for (const auto& place : fixed) assert(O::Places[place.Field] == place.At);
    // Nothing chosen is the unmodified game
    const O::Values none;
    assert(none.Empty() && none[O::OpenForest] == O::ForestClosed && none[O::DoorOfTime] == O::DoorNative &&
           none[O::ZoraFountain] == O::FountainClosed && none[O::Reachable] == O::ReachAll);
    assert(O::Defaults()[O::DoorOfTime] == O::DoorSong);
    std::mt19937 rng(7);
    for (unsigned n = 0; n < 2000; ++n) {
        const auto v = Any(rng);
        O::Values back;
        if (v.Empty()) { assert(!O::Parse(O::Text(v), back)); continue; }
        assert(O::Parse(O::Text(v), back) && back == v);
    }
    O::Values v;
    for (const char* bad : {"", "0", "10", "g", "8 ", "c"}) assert(!O::Parse(bad, v) && v.Empty());
    assert(!O::Parse(std::string(O::UsedBits / 4 + 1, '0') + "1", v) && !O::Parse(std::string(257, '1'), v));
}

void Menus() {
    std::set<unsigned> shown;
    for (const auto& section : Pages::Sections)
        for (unsigned i = 0; i < section.Count; ++i) {
            const auto& line = section.Lines[i];
            assert(line.Label && *line.Help && section.Count <= 30);
            if (line.Rule == Pages::Own::None) assert(shown.insert(line.Field).second);
        }
    assert(shown.size() == O::FieldCount - 1 && !shown.count(O::Generation));
    // Walk every line through all of its choices and back, from many sets of rules
    std::mt19937 rng(11);
    for (unsigned n = 0; n < 400; ++n) {
        auto l = Pages::NewGame(n & 1);
        l.Rules = Any(rng);
        l.Excluded = rng() & Excludable(l);
        Pages::Settle(l);
        for (const auto& section : Pages::Sections)
            for (unsigned i = 0; i < section.Count; ++i) {
                const auto& line = section.Lines[i];
                std::set<std::string> values;
                for (unsigned k = 0; k < 12; ++k) {
                    assert(ValidOptions(l.Pool) && ValidSettings(l.Pool, l.Starter) && O::Valid(l.Rules) && !(l.Excluded & ~Excludable(l)));
                    values.insert(Pages::Value(line, l));
                    Pages::Change(line, l, k % 3 == 2 ? -1 : 1);
                }
                assert(!values.empty() && !values.count(""));
            }
    }
    auto l = Pages::NewGame(false);
    const auto line = [](Pages::Own rule, O::Field field = O::FieldCount) -> const Pages::Line& {
        for (const auto& section : Pages::Sections)
            for (unsigned i = 0; i < section.Count; ++i)
                if (section.Lines[i].Rule == rule && section.Lines[i].Field == field) return section.Lines[i];
        std::abort();
    };
    const auto& age = line(Pages::Own::Age);
    const auto& forest = line(Pages::Own::None, O::OpenForest);
    assert(!Pages::Active(age, l) && Pages::Value(age, l) == "Child");
    Pages::Change(age, l);
    assert(!(l.Pool & AgeMask));
    Pages::Change(forest, l);
    assert(Pages::Value(forest, l) == "Open Forest" && Pages::Active(age, l));
    Pages::Change(age, l);
    assert(Pages::Value(age, l) == "Adult");
    {
        // The early chests' own line for it, which follows the forest and the age
        auto early = l;
        early.Rules.Set(O::Generation, O::EarlyChests);
        const auto& spawns = line(Pages::Own::Spawns);
        assert(!Pages::Active(spawns, l));
        Pages::Change(spawns, early);
        assert(Pages::Value(spawns, early) == "Adult");
        Pages::Change(forest, early, -1);
        assert(Pages::Value(forest, early) == "Closed Forest" && !(early.Pool & (AgeMask | RegionalStart)));
    }
    Pages::Change(forest, l, -1);
    assert(!(l.Pool & AgeMask));
    {
        // Lines which belong to one choice come with it
        auto v = Pages::NewGame(false);
        const auto& bridge = line(Pages::Own::None, O::Bridge);
        const auto shown = [&](O::Field field) { return Pages::Shown(line(Pages::Own::None, field), v); };
        assert(Pages::Value(bridge, v) == "Medallions" && shown(O::BridgeMedallions) && !shown(O::BridgeStones) && !shown(O::EmptyCount));
        Pages::Change(bridge, v, -1);
        assert(shown(O::BridgeStones) && !shown(O::BridgeMedallions));
        Pages::Change(line(Pages::Own::None, O::EmptyMode), v);
        v.Rules.Switch(O::EmptyDungeons, 2, true);
        assert(shown(O::EmptyDungeons) && O::GoalsOf(v.Rules, 1).Empty == 4);
        Pages::Change(line(Pages::Own::None, O::EmptyMode), v);
        assert(!v.Rules.Chosen(O::EmptyDungeons) && shown(O::EmptyRewards));
        Pages::Change(line(Pages::Own::None, O::TriforceHunt), v);
        assert(!Pages::Active(line(Pages::Own::None, O::GanonKey), v) && shown(O::TriforceGoal));
        Pages::Change(line(Pages::Own::None, O::TriforceCount), v, -15);
        assert(Pages::Value(line(Pages::Own::None, O::TriforceGoal), v) == "15");
    }
    const auto& mode = line(Pages::Own::None, O::ShortcutMode);
    const auto& list = line(Pages::Own::None, O::Shortcuts);
    assert(!Pages::Active(list, l));
    Pages::Change(mode, l);
    l.Rules.Switch(O::Shortcuts, 3, true);
    assert(Pages::Active(list, l) && O::ShortcutMask(l.Rules, 1, false) == 8);
    Pages::Change(mode, l);
    assert(!l.Rules.Chosen(O::Shortcuts) && O::ShortcutMask(l.Rules, 1, false) == 255);
    Pages::Change(mode, l);
    std::set<unsigned> masks;
    for (uint32_t seed = 1; seed <= 2000; ++seed) masks.insert(O::ShortcutMask(l.Rules, seed, seed & 1));
    assert(masks.count(0) && masks.count(255) && masks.size() > 150);
}

void Codes() {
    std::mt19937 rng(3);
    unsigned longest = 0;
    for (unsigned n = 0; n < 600; ++n) {
        const bool mq = n & 1;
        auto l = Pages::NewGame(mq);
        if (n > 1) {
            l.Rules = Any(rng);
            l.Excluded = rng() % 3 ? 0 : 1U << (rng() % 5);
            if (!(l.Excluded & Excludable(l))) l.Excluded = 0;
            if (rng() & 1) l.Extras = Starting::Hearts.Set(l.Extras, rng() % 18) | (rng() & 1 ? Starting::HeroMode : 0);
            if (rng() & 1) l.Starter = AllSongs & rng();
        }
        Adapt(l, rng);
        if (l.Rules.Empty()) continue;
        uint32_t seed = 0;
        Rewards items{};
        for (uint32_t s = 1 + rng() % 900000; !seed; ++s)
            if (auto world = l; l.Rules.Full() ? Playable(world, s) : Generate(l, s, items)) seed = s;
        const auto code = ShareCode(l, seed);
        assert(code.size() >= 16 && code.size() == CodeLength(code) && code.size() % 4 == 0 && OpenCode(code));
        longest = std::max(longest, unsigned(code.size()));
        assert(code[1] == (mq ? '7' : '6') && GroupCode(code).size() == code.size() / 4 * 6 - 2);
        Layout back{mq};
        uint32_t read = 0;
        assert(!ReadCode(code, read, back));
        assert(back.Shut == l.Shut && read == seed && back.Pool == l.Pool && back.Excluded == l.Excluded && back.Starter == l.Starter &&
               back.Extras == l.Extras && back.Rules == l.Rules && ShareCode(back, read) == code);
        // Every single wrong digit and the other quest are refused and change nothing
        const auto kept = back;
        for (unsigned i = 0; i < code.size() && n < 60; ++i) {
            auto wrong = code;
            wrong[i] = char('0' + (wrong[i] - '0' + 1 + rng() % 9) % 10);
            assert(ReadCode(wrong, read, back));
        }
        Layout reversed = back;
        reversed.Mq = !mq;
        assert(ReadCode(code, read, reversed));
        assert(back.Rules == kept.Rules && reversed.Rules == kept.Rules && back.Shut == kept.Shut && read == seed);
        // A caller which knows nothing of these settings does not lose them silently
        assert(ReadCode(code, mq, read, back.Pool, &back.Excluded, &back.Starter, &back.Extras));
        // A changed word with a correct check digit is never read as something else
        for (unsigned i = 11; i + 1 < code.size() && n < 60; i += 4) {
            auto wrong = code.substr(0, code.size() - 1);
            char digits[16];
            std::snprintf(digits, sizeof(digits), "%04u", unsigned(rng() % 10000));
            wrong.replace(i, 4, digits);
            wrong += CodeCheckDigit(wrong);
            Layout other{mq};
            uint32_t at = 0;
            if (wrong != code && !ReadCode(wrong, at, other))
                assert(ShareCode(other, at) == wrong);
        }
    }
    // Typed digit by digit, the length is known after the fourth
    const auto code = ShareCode(Pages::NewGame(false), 1);
    assert(CodeLength(code.substr(0, 4)) == code.size() && CodeLength("06") == LoadoutDigits && CodeLength("0600") == 12);
    for (const char* bad : {"060000000000", "069910000000"}) {
        Layout l{};
        uint32_t s = 0;
        assert(ReadCode(bad, false, s, l.Pool, &l.Excluded, &l.Starter, &l.Extras, &l.Rules));
    }
    // More exclusions than a code can hold give none, never a shorter one
    auto many = Pages::NewGame(false);
    for (unsigned i = 0; i < 110; ++i) many.Shut.Set(i * 3);
    assert(ShareCode(many, 1).empty());
    std::printf("Longest code %u digits, a new game's %zu.\n", longest, code.size());
}

// A key ring which holds the boss key opens the boss's door, in the chest as from the start.
void KeyRings() {
    for (bool mq : {false, true})
        for (unsigned keys = 0; keys < O::Rows[O::SmallKeys].Count; ++keys) {
            auto l = Pages::NewGame(mq);
            l.Rules.Set(O::SmallKeys, keys);
            l.Rules.Set(O::RingMode, O::RingsAll);
            l.Rules.Set(O::RingBossKey, 1);
            Pages::Settle(l);
            Placement items;
            const auto seed = Logic::Roll(l, 1 + keys, items);
            assert(seed);
            const auto world = Logic::Restore(l, seed, items);
            const Logic::Search found(world);
            unsigned bosses = 0, given = 0;
            for (unsigned i = 0; i < world.Rules->PlaceCount; ++i) {
                const auto kind = world.Rules->Places[i].Kind;
                if (kind == Logic::HeartPlace || kind == Logic::RewardPlace) bosses += found.Has(i);
            }
            for (const auto& [item, count] : Logic::GivenAtStart(l, seed)) given += Logic::Items[item].Kind == Logic::BossKeyItem;
            const auto range = Logic::ShuffleOf(l, seed).Keys;
            assert(bosses >= 16 && given == (range == Logic::Range::Remove ? 5 : 0));
        }
}

void Records() {
    const fs::path root = fs::temp_directory_path() / "oq_settings_test";
    fs::remove_all(root);
    fs::create_directories(root);
    std::mt19937 rng(5);
    const Name name{'L', 'i', 'n', 'k'};
    unsigned full = 0, early = 0;
    for (unsigned n = 0; n < 60; ++n) {
        const int slot = int(n % 6);
        auto l = Pages::NewGame(slot >= 3);
        l.Rules = n == 1 ? O::Values{} : Any(rng);
        if (n & 2) l.Extras = Starting::Hearts.Set(0, 5);
        Adapt(l, rng);
        uint32_t seed = 1 + rng() % 1000;
        Rewards items{};
        Placement placed;
        if (l.Rules.Full()) seed = Logic::Roll(l, seed, placed);
        else while (!Generate(l, seed, items)) ++seed;
        if (!seed) continue;   // Rules which no arrangement satisfies
        ++(l.Rules.Full() ? full : early);
        Adventure game{seed, name, l.Pool};
        game.Excluded = l.Excluded, game.Starter = l.Starter, game.Extras = l.Extras, game.Rules = l.Rules, game.Shut = l.Shut;
        {
            Files files;
            files.Open(root);
            // The full item pool is never stored without its items.
            assert(files.Store(slot, game) != l.Rules.Full());
            game.Placed = placed;
            assert(files.Store(slot, game));
            // A copy of a file keeps everything.
            const int other = slot >= 3 ? 3 + (slot - 2) % 3 : (slot + 1) % 3;
            assert(files.Store(other, files[slot]) && files[other].Placed == placed && files[other].Shut == l.Shut &&
                   files[other].Rules == l.Rules && files[other].Items == files[slot].Items && files.Store(other, Adventure{}));
        }
        Files files;
        files.Open(root);
        assert(files[slot].Matches(name) && files[slot].Rules == l.Rules && files[slot].Items == items && files[slot].Extras == l.Extras &&
               files[slot].Placed == placed && files[slot].Shut == l.Shut);
        const auto path = root / ("ocarinaquest_randomizer_" + std::to_string(slot) + ".txt");
        std::string line;
        std::getline(std::ifstream(path) >> std::ws, line);
        assert(line.starts_with(l.Rules.Empty() ? (l.Extras ? "OQ12 " : "OQ8 ") : "OQ14 ") || l.Rules.Empty());
        if (l.Rules.Empty()) continue;
        // Damage to the settings is refused, never read as other rules
        const auto text = " " + O::Text(l.Rules) + " ";
        for (const std::string& bad : {std::string(" "), std::string(" 0 "), text.substr(0, text.size() - 1) + "0 ",
                                       text.substr(0, text.size() - 1) + std::string(200, '0') + "1 ", std::string(" zz ")}) {
            auto broken = line;
            broken.replace(broken.find(text), text.size(), bad);
            std::ofstream(path, std::ios::trunc) << broken << '\n';
            Files again;
            again.Open(root);
            assert(again[slot].Broken && !again[slot].Matches(name));
        }
        // Nor is a changed item, or anything after the record
        for (unsigned k = 0; k < 12; ++k) {
            auto broken = line;
            if (k < 10) {
                auto& c = broken[7 + rng() % (broken.size() - 7)];
                c = c == '1' ? '2' : '1';
            } else broken += k == 10 ? " 1" : "\n1";
            std::ofstream(path, std::ios::trunc) << broken << '\n';
            Files again;
            again.Open(root);
            assert(again[slot].Broken);
        }
        std::ofstream(path, std::ios::trunc) << line << '\n';
        Files again;
        again.Open(root);
        assert(again[slot].Matches(name));
    }
    assert(full > 10 && early > 10);
    for (const bool mq : {false, true}) {
        Presets saved;
        saved.Open(root, mq);
        assert(saved.List().empty());
        std::map<std::string, Layout> made;
        for (unsigned i = 0; i < 24; ++i) {
            auto l = Pages::NewGame(mq, i & 1 ? SkipIntro | EnemyMask : 0);
            if (i) l.Rules = Any(rng);
            if (i == 2) l.Rules = {};
            if (i & 4) l.Extras = Starting::Hearts.Set(Starting::HeroMode, 7);
            if (i & 8) l.Starter = AllSongs & rng();
            Adapt(l, rng);
            const std::string called = i == 3 ? "a/b:c?" : i == 4 ? "CON" : i == 5 ? "Trail..." : i == 6 ? "\xC3\x89pona's ride" : "Preset " + std::to_string(100 - i);
            const int at = saved.Save(called, l);
            assert(at >= 0 && saved.List()[at].Name == called && saved.Taken(called));
            made[called] = l;
        }
        Presets again;
        again.Open(root, mq);
        assert(again.List().size() == made.size());
        for (const auto& preset : again.List()) {
            const auto& l = made.at(preset.Name);
            for (unsigned i = 0; i < O::FieldCount; ++i)
                if (preset.Rules.Rules[O::Field(i)] != l.Rules[O::Field(i)] || preset.Rules.Rules.Mask(O::Field(i)) != l.Rules.Mask(O::Field(i)))
                    std::fprintf(stderr, "%s: %s is %u, was %u\n", preset.Name.c_str(), O::Rows[i].Id, preset.Rules.Rules[O::Field(i)], l.Rules[O::Field(i)]);
            assert(preset.Readable && !preset.Skipped && preset.Rules.Mq == mq && preset.Rules.Rules == l.Rules && preset.Rules.Pool == l.Pool &&
                   preset.Rules.Shut == l.Shut && preset.Rules.Excluded == l.Excluded && preset.Rules.Starter == l.Starter && preset.Rules.Extras == l.Extras);
        }
        // Written over, renamed and deleted
        const auto one = again.List()[3];
        auto l = Pages::NewGame(mq);
        assert(again.Replace(3, l) && again.List()[3].Name == one.Name && again.List()[3].Rules.Rules == l.Rules);
        fs::rename(one.File, one.File.parent_path() / "Mine.cfg");
        again.Open(root, mq);
        assert(std::any_of(again.List().begin(), again.List().end(), [](const Preset& p) { return p.Name == "Mine" && p.Readable; }));
        while (!again.List().empty()) assert(again.Erase(0));
        // Written by hand: spaces, capitals, missing and unknown lines
        const auto folder = root / "randomizer_presets";
        std::ofstream(folder / "hand.cfg") << "\xEF\xBB\xBFquest =  " << (mq ? "master quest" : "NORMAL") << "\r\nopen_forest=open forest\r\n"
            "key_rings_choice = Choose Dungeons\nkey_rings = fire temple, Water Temple\nnonsense = 3\nshuffle_beans = maybe\n";
        std::ofstream(folder / "broken.cfg") << "options = 12\nquest = Normal\n";
        std::ofstream(folder / "other.txt") << "quest = Normal\n";
        again.Open(root, mq);
        assert(again.List().size() == 2 && again.List()[0].Name == "broken" && !again.List()[0].Readable);
        const auto& hand = again.List()[1];
        assert(hand.Readable && hand.Skipped == 2 && hand.Rules.Rules[O::OpenForest] == O::ForestOpen && hand.Rules.Rules.Chosen(O::Rings) == 2 &&
               hand.Rules.Rules.Full() && !hand.Rules.Rules[O::Beans]);
        fs::remove_all(folder);
        // The numbered presets of earlier builds
        const auto numbered = root / (std::string("ocarinaquest_preset_") + (mq ? "mq_2.txt" : "normal_2.txt"));
        std::ofstream(numbered) << "OQP1 " << int(mq) << " 1 127 0 0\n";
        again.Open(root, mq);
        assert(again.List().size() == 1 && again.List()[0].Name == "Preset 2" && again.List()[0].Readable && again.List()[0].Rules.Pool == 127 &&
               again.List()[0].Rules.Rules.Empty());
        assert(again.Replace(0, l) && !fs::exists(numbered) && again.List().size() == 1 && again.List()[0].Rules.Rules == l.Rules && again.Erase(0));
        std::ofstream(numbered) << "OQP1 " << int(!mq) << " 1 127 0 0\n";
        again.Open(root, mq);
        assert(again.List().size() == 1 && !again.List()[0].Readable && again.Erase(0));
    }
    fs::remove_all(root);
}

// What opens without anything in hand, for each setting on its own
void Rules() {
    using namespace Logic;
    const auto with = [](O::Field field, unsigned choice, bool mq = false) {
        Layout l{mq, DefaultPool};
        l.Rules.Set(field, choice);
        Rewards items{};
        assert(Generate(l, 1, items));
        return BuildWorld(l, 1, items);
    };
    // Take the items out of the world and leave what Link does
    const auto strip = [](World& world) {
        for (unsigned i = 0; i < world.Rules->PlaceCount; ++i)
            if (world.Rules->Places[i].Check != 1 && world.Holds[i] != Item::Time_Travel) world.Holds[i] = Item::None;
    };
    const auto reaches = [&](const World& world, const char* region, AgeIndex age, std::initializer_list<uint16_t> owned = {}) {
        auto bare = world;
        strip(bare);
        for (auto item : owned) bare.Start[item] = 10;
        const Search found(bare, ~0U);
        const unsigned at = bare.Region(region);
        assert(at < bare.Rules->RegionCount);
        return found.At(at, age);
    };
    for (const bool mq : {false, true}) {
        assert(!reaches(with(O::OpenForest, O::ForestClosed, mq), "Hyrule Field", AsChild));
        assert(reaches(with(O::OpenForest, O::ForestClosedDeku, mq), "Hyrule Field", AsChild));
        assert(!reaches(with(O::OpenForest, O::ForestClosedDeku, mq), "KF Outside Deku Tree", AsChild));
        assert(reaches(with(O::OpenForest, O::ForestOpen, mq), "KF Outside Deku Tree", AsChild));

        const auto gate = [&](unsigned choice) {
            auto world = with(O::KakarikoGate, choice, mq);
            world.Settings[open_forest] = Value::open_forest_open;
            return world;
        };
        assert(!reaches(gate(O::GateClosed), "Death Mountain", AsChild) && reaches(gate(O::GateOpen), "Death Mountain", AsChild));
        assert(!reaches(gate(O::GateLetter), "Death Mountain", AsChild));
        assert(reaches(gate(O::GateLetter), "Death Mountain", AsChild, {Item::Zeldas_Letter}));

        // Each choice for the door against each thing in hand
        const uint16_t stones[] = {Item::Kokiri_Emerald, Item::Goron_Ruby, Item::Zora_Sapphire};
        for (unsigned choice = 0; choice < 6; ++choice)
            for (unsigned have = 0; have < 8; ++have) {
                auto world = with(O::DoorOfTime, choice, mq);
                world.Settings[open_forest] = Value::open_forest_open;
                strip(world);
                world.Start[Item::Ocarina] = have & 1 ? 2 : 1;
                if (have & 2) world.Start[Item::Song_of_Time] = 1;
                if (have & 4) for (auto stone : stones) world.Start[stone] = 1;
                const bool adult = Search(world, ~0U).At(world.Region("Hyrule Field"), AsAdult);
                const uint32_t quest = have & 4 ? Gates::Stones : 0;
                // The game asks the same question of the altar, and of the stones on entry
                const bool opens = choice == O::DoorOpen || (choice == O::DoorStones && quest) ||
                                   ((have & 2) && Gates::AltarListens(choice, quest, have & 1 ? 8 : 7));
                if (adult != opens) std::fprintf(stderr, "door %u, owned %u: rules %d, game %d\n", choice, have, adult, opens);
                assert(adult == opens);
            }

        const auto fountain = [&](unsigned choice) {
            auto world = with(O::ZoraFountain, choice, mq);
            world.Settings[open_forest] = Value::open_forest_open;
            world.Settings[open_door_of_time] = Value::open_door_of_time_open;
            return world;
        };
        const auto lullaby = {uint16_t(Item::Zeldas_Lullaby), uint16_t(Item::Ocarina), uint16_t(Item::Bomb_Bag)};
        assert(!reaches(fountain(O::FountainClosed), "Zoras Fountain", AsChild, lullaby) &&
               !reaches(fountain(O::FountainClosed), "Zoras Fountain", AsAdult, lullaby));
        assert(!reaches(fountain(O::FountainAdult), "Zoras Fountain", AsChild, lullaby) &&
               reaches(fountain(O::FountainAdult), "Zoras Fountain", AsAdult, lullaby));
        assert(reaches(fountain(O::FountainOpen), "Zoras Fountain", AsChild, lullaby));
        // The letter's place holds an empty bottle then
        const auto open = fountain(O::FountainOpen), closed = fountain(O::FountainClosed);
        for (unsigned i = 0; i < open.Rules->PlaceCount; ++i)
            if (!std::strcmp(open.Name(i), "LH Underwater Item"))
                assert(open.Holds[i] == Item::Bottle && closed.Holds[i] == Item::Rutos_Letter);

        const auto fortress = with(O::GerudoFortress, O::FortressOpen, mq);
        assert(fortress.Start[Item::Gerudo_Membership_Card] == 1);
        unsigned keys[3]{};
        for (unsigned choice = 0; choice < 3; ++choice) {
            const auto world = with(O::GerudoFortress, choice, mq);
            for (unsigned i = 0; i < world.Rules->PlaceCount; ++i) keys[choice] += world.Holds[i] == Item::Small_Key_Thieves_Hideout;
        }
        assert(keys[0] == 4 && keys[1] == 1 && keys[2] == 0);
        const auto all = with(O::ShortcutMode, O::ShortcutsAll, mq), off = with(O::ShortcutMode, O::ShortcutsOff, mq);
        for (auto setting : {shortcuts_Deku_Tree, shortcuts_Dodongos_Cavern, shortcuts_Jabu_Jabus_Belly, shortcuts_Forest_Temple,
                             shortcuts_Fire_Temple, shortcuts_Shadow_Temple, shortcuts_Spirit_Temple})
            assert(all.Settings[setting] == 1 && off.Settings[setting] == 0);
    }
    // New games with the reference's defaults and with everything open can be proved
    unsigned proved[2][2]{};
    for (const bool mq : {false, true})
        for (unsigned open = 0; open < 2; ++open)
            for (uint32_t seed = 1; seed <= 40; ++seed) {
                auto l = Early(mq);
                if (open) l.Rules.Set(O::OpenForest, O::ForestOpen).Set(O::KakarikoGate, O::GateOpen).Set(O::DoorOfTime, O::DoorOpen)
                                 .Set(O::ZoraFountain, O::FountainOpen).Set(O::GerudoFortress, O::FortressOpen)
                                 .Set(O::ShortcutMode, O::ShortcutsAll);
                Rewards items{};
                proved[mq][open] += Logic::Validate(l, seed, items);
                if (seed > 10) continue;
                // The full item pool with the same ways open
                auto full = Pages::NewGame(mq);
                for (auto f : {O::OpenForest, O::KakarikoGate, O::DoorOfTime, O::ZoraFountain, O::GerudoFortress, O::ShortcutMode})
                    full.Rules.Set(f, l.Rules[f]);
                Placement all;
                assert(Logic::Accept(full, seed, all));
                const auto world = Logic::Restore(full, seed, all);
                const Logic::Search found(world);
                assert(found.Won());
                for (const auto& entry : all.Entries) assert(found.Has(Logic::PlaceCoded(*world.Rules, entry.Place)));
            }
    std::fprintf(stderr, "Proved of 40: defaults %u and %u, all open %u and %u.\n", proved[0][0], proved[1][0], proved[0][1], proved[1][1]);
    assert(proved[0][0] >= 38 && proved[1][0] >= 25 && proved[0][1] >= 38 && proved[1][1] >= 25);
    // Required Only accepts what All refuses, never the other way round
    unsigned extra = 0;
    for (uint32_t seed = 1; seed <= 60; ++seed) {
        auto l = Early(true);
        Rewards items{};
        const bool everything = Logic::Validate(l, seed, items);
        l.Rules.Set(O::Reachable, O::ReachRequired);
        const bool required = Logic::Validate(l, seed, items);
        assert(required || !everything);
        extra += required && !everything;
    }
    std::fprintf(stderr, "Required Only accepts %u more of 60.\n", extra);
}

void Flags() {
    constexpr uint32_t events = 0xeec, info = 0xf10;
    const auto load = [](Bus& bus, const O::Values& v, bool mq = false, uint32_t seed = 1) { Gates::OnLoad(bus, v, seed, mq); };
    const auto same = [](const Bus& a, const Bus& b) { return a.bytes == b.bytes; };
    const Bus fresh;
    // The unmodified game and the reference's defaults write nothing
    for (const auto& v : {O::Values{}, O::Defaults()}) {
        Bus bus;
        load(bus, v);
        assert(same(bus, fresh));
    }
    const auto only = [](O::Field field, unsigned choice) { O::Values v; v.Set(field, choice); return v; };
    {
        Bus bus;
        load(bus, only(O::OpenForest, O::ForestOpen));
        assert(bus.Half(events) == 0x10);
        const auto once = bus;
        load(bus, only(O::OpenForest, O::ForestOpen));
        assert(same(bus, once));
        Bus deku;
        load(deku, only(O::OpenForest, O::ForestClosedDeku));
        assert(same(deku, fresh));
    }
    for (auto choice : {O::GateOpen, O::GateLetter}) {
        Bus bus;
        load(bus, only(O::KakarikoGate, choice));
        assert(same(bus, fresh));
        bus.Write16(Gates::Save + events + 8, 1);
        load(bus, only(O::KakarikoGate, choice));
        assert(bus.Half(info + 14) == 0x40);
    }
    {
        Bus bus;
        load(bus, only(O::DoorOfTime, O::DoorStones));
        assert(same(bus, fresh));
        bus.Write32(Gates::Save + 0xbc, 0x000c0000);
        load(bus, only(O::DoorOfTime, O::DoorStones));
        assert(!bus.Half(events + 8));
        bus.Write32(Gates::Save + 0xbc, Gates::Stones);
        load(bus, only(O::DoorOfTime, O::DoorStonesSong));
        assert(!bus.Half(events + 8));
        load(bus, only(O::DoorOfTime, O::DoorStones));
        assert(bus.Half(events + 8) == 0x800);
    }
    {
        // King Zora out of the way for the adult and back for the child
        const auto v = only(O::ZoraFountain, O::FountainAdult);
        Bus bus;
        bus.Write32(Gates::Save + 4, 1);
        const auto child = bus;
        load(bus, v);
        assert(same(bus, child));
        bus.Write32(Gates::Save + 4, 0);
        load(bus, v);
        assert(bus.Half(events + 6) == 8);
        load(bus, v);
        bus.Write32(Gates::Save + 4, 1);
        load(bus, v);
        assert(same(bus, child));
        // Moved by the letter he stays away
        bus.Write16(Gates::Save + events + 6, 8);
        for (unsigned age : {0U, 1U, 0U, 1U}) {
            bus.Write32(Gates::Save + 4, age);
            load(bus, v);
            assert(bus.Half(events + 6) == 8);
        }
    }
    for (auto choice : {O::FortressFast, O::FortressOpen}) {
        Bus bus;
        load(bus, only(O::GerudoFortress, choice));
        const bool open = choice == O::FortressOpen;
        assert(bus.Half(events + 18) == (open ? 0xf : 0xe) && bus.Word(0xec + 28 * 12 + 4) == (open ? 0xf01feU : 0xd01dcU) &&
               bus.Word(0xec + 28 * 12 + 12) == (open ? 0xd400U : 0xc400U) && bus.Word(0xbc) == (open ? Gates::Card : 0));
    }
    for (unsigned i = 0; i < std::size(O::ShortcutDungeons); ++i)
        for (const bool mq : {false, true}) {
            auto v = only(O::ShortcutMode, O::ShortcutsChosen);
            v.Switch(O::Shortcuts, i, true);
            Bus bus;
            load(bus, v, mq);
            std::set<unsigned> scenes;
            for (unsigned scene = 0; scene < 124; ++scene)
                for (unsigned word = 0; word < 28; word += 4) if (bus.Word(0xec + 28 * scene + word)) scenes.insert(scene);
            constexpr unsigned own[] = {0, 1, 2, 3, 4, 5, 7, 6};
            assert(i == 5 ? scenes.empty() : scenes.count(own[i]) && scenes.size() == (i == 1 ? 2 : 1));
        }
    {
        // A write which fails is made at the next place
        Bus bus;
        bus.refuse = Gates::Save + events;
        load(bus, only(O::OpenForest, O::ForestOpen));
        assert(same(bus, fresh));
        bus.refuse = 0;
        load(bus, only(O::OpenForest, O::ForestOpen));
        assert(bus.Half(events) == 0x10);
    }
    // Each question sees its answer and leaves the save as it was
    using namespace Gates;
    const struct { O::Field Field; unsigned Choice; uint32_t Asks, Ends, At; uint32_t Sees; } questions[] = {
        {O::OpenForest, O::ForestOpen, ExitBoy, ExitBoyMoved, 0xbc, Emerald},
        {O::OpenForest, O::ForestClosedDeku, ExitBoy, ExitBoyMoved, 0xbc, Emerald},
        {O::OpenForest, O::ForestClosed, ExitBoy, ExitBoyMoved, 0xbc, 0},
        {O::KakarikoGate, O::GateOpen, VillageGate, VillageGateOpen, info + 12, 0x40U << 16},
        {O::KakarikoGate, O::GateLetter, VillageGate, VillageGateOpen, info + 12, 0},
        {O::DoorOfTime, O::DoorSong, Altar, AltarLeaves, events + 8, 0},
        {O::DoorOfTime, O::DoorOcarinaSong, Altar, AltarLeaves, events + 8, 0x800},
        {O::DoorOfTime, O::DoorStones, Altar, AltarLeaves, events + 8, 0x800},
    };
    for (const auto& q : questions) {
        Bus bus;
        auto v = only(q.Field, q.Choice);
        if (v.Empty()) v = only(O::Reachable, O::ReachGoals);
        Ask(bus, q.Asks, &v, 1);
        assert(bus.Word(q.At) == q.Sees);
        // Something else in the same word may change meanwhile
        bus.Write32(Save + q.At, bus.Word(q.At) | 0x80000000U);
        Ask(bus, q.Ends, &v, 1);
        assert(bus.Word(q.At) == 0x80000000U);
        Bus standard;
        Ask(standard, q.Asks, nullptr, 1);
        const O::Values none;
        Ask(standard, q.Asks, &none, 1);
        Ask(standard, q.Ends, nullptr, 1);
        assert(same(standard, fresh));
    }
    {
        // What Link really owns is not taken away
        Bus bus;
        bus.Write32(Save + 0xbc, Emerald);
        const auto v = only(O::OpenForest, O::ForestOpen);
        Ask(bus, ExitBoy, &v, 1);
        Ask(bus, ExitBoyMoved, &v, 1);
        assert(bus.Word(0xbc) == Emerald);
    }
    {
        // The bridge looks for two medallions and the Light Arrows, whatever it is meant to ask for.
        constexpr uint32_t arrows = 0x9c, two = 0x18;
        const auto sees = [&](Bus& bus, const O::Values& v) {
            const auto before = bus;
            Ask(bus, Bridge, &v, 1);
            const bool open = (bus.Word(0xbc) & two) == two && (bus.Word(arrows) & 0xff) == 0x12;
            Ask(bus, BridgeLeaves, &v, 1);
            assert(same(bus, before));
            return open;
        };
        struct { unsigned Choice; O::Field Field; unsigned Need; uint32_t At, Few, Enough; } const asks[] = {
            {O::BridgeByMedallions, O::BridgeMedallions, 3, 0xbc, 0x03, 0x07}, {O::BridgeByMedallions, O::BridgeMedallions, 2, 0xbc, 0x10 | Stones, 0x18},
            {O::BridgeByStones, O::BridgeStones, 2, 0xbc, 0x3f | Emerald, Stones}, {O::BridgeByRewards, O::BridgeRewards, 8, 0xbc, 0x3f | Emerald, 0x3f | Stones},
            {O::BridgeByTokens, O::BridgeTokens, 40, 0xe8, 39, 40}, {O::BridgeByHearts, O::BridgeHearts, 5, 0x40, 0x4fU << 16, 0x50U << 16},
        };
        for (const auto& ask : asks) {
            auto v = O::Defaults();
            v.Set(O::Bridge, ask.Choice).Set(ask.Field, ask.Need - O::Rows[ask.Field].Least);
            assert(O::GoalsOf(v, 1).Bridge.Count == ask.Need);
            Bus bus;
            bus.Write32(Save + arrows, 0xffffffffU);
            bus.Write32(Save + ask.At, ask.Few);
            assert(!sees(bus, v));
            bus.Write32(Save + ask.At, ask.Enough);
            assert(sees(bus, v));
        }
        auto v = O::Defaults();
        v.Set(O::Bridge, O::BridgeNative);
        Bus bus;
        bus.Write32(Save + 0xbc, two);
        bus.Write32(Save + arrows, 0xffffffffU);
        assert(!sees(bus, v));
        bus.Write32(Save + arrows, 0xffffff12U);
        assert(sees(bus, v));
        // Its own flag once it is there for good, and those of the trials which are skipped
        v.Set(O::Bridge, O::BridgeOpen).Set(O::Trials, 0);
        Bus fresh;
        load(fresh, v);
        assert(fresh.Half(events + 8) & 0x2000);
        assert(fresh.Half(events + 20) == 0x2000 && fresh.Half(events + 22) == 0xf800 && fresh.Half(events + 24) == 8);
        v.Set(O::Trials, 5);
        Bus one;
        load(one, v);
        assert(std::popcount(unsigned(one.Half(events + 20)) | unsigned(one.Half(events + 22)) << 16) == 1 && !one.Half(events + 24));
    }
}

int main() {
    List();
    Menus();
    Codes();
    KeyRings();
    Records();
    Rules();
    Flags();
    std::puts("Settings passed.");
}
