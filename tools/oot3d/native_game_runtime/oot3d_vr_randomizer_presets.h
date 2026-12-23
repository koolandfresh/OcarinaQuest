// The player's own presets: one .cfg for each, in a folder beside the saves. They are
// plain text with the reference's names for settings, so that a file can be read,
// changed or copied to another headset. Presets from the six numbered places of
// earlier builds are listed as well. A preset holds rules, never a seed or a name
// of a player.
#pragma once

#include "oot3d_vr_randomizer_menu.h"
#include "oot3d_vr_randomizer_plan.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace Oot3dA32Window::Randomizer {

namespace PresetText {
inline std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}
inline bool Same(std::string_view a, std::string_view b) {
    const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return low(x) == low(y); });
}
inline bool Number(std::string_view text, uint64_t& out) {
    if (text.size() < 3 || text[0] != '0' || text[1] != 'x' || text.size() > 18) return false;
    uint64_t value = 0;
    for (char c : text.substr(2)) {
        const auto digit = std::string_view("0123456789abcdef").find(c >= 'A' && c <= 'F' ? char(c + 32) : c);
        if (digit == std::string_view::npos) return false;
        value = value << 4 | digit;
    }
    out = value;
    return true;
}
inline std::string Hex(uint64_t value) {
    std::string text;
    do text.insert(text.begin(), "0123456789abcdef"[value & 15]); while (value >>= 4);
    return "0x" + text;
}
// Of both quests, since the reference's list has one number for a name
inline int PlaceNamed(std::string_view name) {
    for (const auto* map : {&Logic::NormalMap, &Logic::MqMap})
        for (unsigned i = 0; i < map->PlaceCount; ++i)
            if (map->Places[i].Check > 1 && name == Logic::Names[map->Places[i].Name]) return map->Places[i].Code;
    return -1;
}
inline const char* PlaceName(bool mq, unsigned code) {
    for (const auto* map : {mq ? &Logic::MqMap : &Logic::NormalMap, mq ? &Logic::NormalMap : &Logic::MqMap}) {
        const auto place = Logic::PlaceCoded(*map, code);
        if (place < Logic::MaxPlaces) return Logic::Names[map->Places[place].Name];
    }
    return nullptr;
}

inline std::string Write(std::string_view name, const Layout& l) {
    namespace O = Settings;
    std::ostringstream out;
    out << "# OcarinaQuest randomizer preset\n"
           "name = " << name << "\nquest = " << (l.Mq ? "Master Quest" : "Normal") << "\n\n"
           "# Starting age, entrances, starting items, gameplay changes and the VR options\n"
           "options = " << Hex(l.Pool) << "\ninventory = " << Hex(l.Starter) << "\nequipment = " << Hex(l.Extras) << "\n";
    if (l.Excluded) out << "excluded_chests = " << Hex(l.Excluded) << "\n";
    out << "\n# The randomizer's settings by name. One which is missing is at its default.\n";
    for (unsigned i = 0; i < O::FieldCount; ++i) {
        const auto field = O::Field(i);
        const auto& row = O::Rows[i];
        if (!l.Rules.Full() && field >= O::FirstPoolField && field <= O::LastPoolField) continue;
        out << row.Id << " = ";
        if (!row.List()) out << O::Shown(l.Rules, field);
        else {
            const char* between = "";
            for (unsigned k = 0; k < row.Count; ++k) if (l.Rules.Has(field, k)) out << between << row.Choices[k], between = ", ";
            if (!*between) out << "None";
        }
        out << "\n";
    }
    if (!l.Shut.Empty()) {
        out << "\n# Locations without anything important, one on each line\n";
        for (unsigned i = 0; i < O::Marks::Size; ++i)
            if (l.Shut.Has(i)) if (const char* place = PlaceName(l.Mq, i)) out << "exclude = " << place << "\n";
    }
    return out.str();
}

// False if it is no preset. Skipped counts the lines which this build does not know.
inline bool Read(std::istream& in, std::string& name, Layout& l, unsigned& skipped) {
    namespace O = Settings;
    Layout read{false, 0};
    read.Rules = O::Defaults();
    std::string text;
    bool quest = false;
    skipped = 0;
    for (bool first = true; std::getline(in, text); first = false) {
        std::string_view line = text;
        if (first && line.starts_with("\xEF\xBB\xBF")) line.remove_prefix(3);
        line = Trim(line);
        if (line.empty() || line[0] == '#') continue;
        const auto equals = line.find('=');
        if (equals == std::string_view::npos) { ++skipped; continue; }
        const auto key = Trim(line.substr(0, equals)), value = Trim(line.substr(equals + 1));
        uint64_t number = 0;
        if (key == "name") { name = value; continue; }
        if (key == "quest") {
            read.Mq = Same(value, "Master Quest");
            quest = read.Mq || Same(value, "Normal");
            continue;
        }
        if (key == "options" || key == "inventory" || key == "excluded_chests" || key == "equipment") {
            if (!Number(value, number) || (key != "equipment" && number > UINT32_MAX)) return false;
            if (key == "options") read.Pool = unsigned(number);
            else if (key == "inventory") read.Starter = unsigned(number);
            else if (key == "equipment") read.Extras = number;
            else read.Excluded = unsigned(number);
            continue;
        }
        if (key == "exclude") {
            const int place = PlaceNamed(value);
            if (place < 0) ++skipped;
            else read.Shut.Set(unsigned(place));
            continue;
        }
        unsigned field = 0;
        while (field < O::FieldCount && key != O::Rows[field].Id) ++field;
        if (field == O::FieldCount) { ++skipped; continue; }
        const auto& row = O::Rows[field];
        if (row.List()) {
            for (unsigned k = 0; k < row.Count; ++k) read.Rules.Switch(O::Field(field), k, false);
            for (std::string_view rest = value; !rest.empty();) {
                const auto comma = rest.find(',');
                const auto entry = Trim(rest.substr(0, comma));
                rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
                unsigned k = 0;
                while (k < row.Count && !Same(entry, row.Choices[k])) ++k;
                if (k < row.Count) read.Rules.Switch(O::Field(field), k, true);
                else if (!entry.empty() && !Same(entry, "None")) ++skipped;
            }
            continue;
        }
        unsigned choice = 0;
        while (choice < row.Count && !Same(value, row.What == O::Kind::Number ? std::to_string(choice * row.Step + row.Least) : row.Choices[choice]))
            ++choice;
        if (choice < row.Count) read.Rules.Set(O::Field(field), choice);
        else ++skipped;
    }
    if (!quest) return false;
    // A file changed by hand may combine what the menu does not.
    if (!read.Rules.Full()) read.Shut = {}, O::ForgetPool(read.Rules);
    else read.Pool &= ~EarlyItems, read.Starter &= ~GuideMask;
    if (!ValidOptions(read.Pool)) return false;
    Pages::Settle(read);
    if (!O::Valid(read.Rules) || !Starting::Valid(read.Extras) || !ValidSettings(read.Pool, read.Starter) || !OneGenerator(read)) return false;
    l = read;
    return true;
}
} // namespace PresetText

struct Preset {
    std::string Name;
    std::filesystem::path File;
    Layout Rules{};
    bool Readable = false;
    unsigned Skipped = 0;       // Lines of the file which mean nothing to this build
};

class Presets {
    std::filesystem::path folder, root;
    bool master = false;
    std::vector<Preset> list;

    // What a file may be called everywhere. The name itself is kept inside.
    std::filesystem::path PathOf(std::string_view name) const {
        std::string file;
        for (char c : name) file += (unsigned char)(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos ? '_' : c;
        while (!file.empty() && (file.back() == '.' || file.back() == ' ')) file.back() = '_';
        std::string stem(file.substr(0, file.find('.')));
        for (const char* device : {"con", "prn", "aux", "nul"}) if (PresetText::Same(stem, device)) file.insert(0, "_");
        if (stem.size() == 4 && (PresetText::Same(stem.substr(0, 3), "com") || PresetText::Same(stem.substr(0, 3), "lpt"))) file.insert(0, "_");
        if (master) file += " (MQ)";
        file += ".cfg";
        return folder / std::filesystem::path(std::u8string(file.begin(), file.end()));
    }
    static std::string Utf8(const std::filesystem::path& path) {
        const auto text = path.u8string();
        return {text.begin(), text.end()};
    }
    // The numbered presets of earlier builds
    bool ReadNumbered(int index, Preset& out) const {
        out.File = root / (std::string("ocarinaquest_preset_") + (master ? "mq_" : "normal_") + std::to_string(index + 1) + ".txt");
        std::error_code ec;
        if (!std::filesystem::is_regular_file(out.File, ec)) return false;
        out.Name = "Preset " + std::to_string(index + 1);
        if (std::filesystem::file_size(out.File, ec) > 512 || ec) return true;
        std::ifstream in(out.File);
        std::string version, extra, text;
        int bank, saved;
        Layout rules{master};
        if (!(in >> version >> bank >> saved >> rules.Pool >> rules.Excluded >> rules.Starter) ||
            (version != "OQP1" && version != "OQP2" && version != "OQP3") || (version != "OQP1" && !(in >> rules.Extras)) ||
            (version != "OQP1" && !rules.Extras) || (version == "OQP3") != bool(rules.Extras & Starting::GameplayMask) ||
            bank != int(master) || saved != index || (in >> extra) || (!rules.Pool && !rules.Starter && !rules.Extras) ||
            !Starting::Valid(rules.Extras) || !ValidOptions(rules.Pool) || !ValidSettings(rules.Pool, rules.Starter) ||
            (rules.Excluded & ~Excludable(rules))) return true;
        out.Rules = rules, out.Readable = true;
        return true;
    }

public:
    static constexpr unsigned LongestName = 20;

    void Open(const std::filesystem::path& directory, bool mq) {
        root = directory, folder = directory / "randomizer_presets", master = mq;
        list.clear();
        if (directory.empty()) return;
        std::error_code ec;
        for (std::filesystem::directory_iterator at(folder, ec), end; !ec && at != end && list.size() < 500; at.increment(ec)) {
            std::error_code here;
            if (!at->is_regular_file(here) || here || !PresetText::Same(Utf8(at->path().extension()), ".cfg")) continue;
            Preset found;
            found.File = at->path();
            auto stem = Utf8(found.File.stem());
            std::string named;
            const auto size = at->file_size(here);
            if (!here && size < (1U << 18)) {
                std::ifstream in(found.File, std::ios::binary);
                found.Readable = PresetText::Read(in, named, found.Rules, found.Skipped);
            }
            // The other quest has a list of its own.
            if (found.Readable && found.Rules.Mq != master) continue;
            // A file renamed by hand has taken its new name.
            found.Name = !named.empty() && PathOf(named).filename() == found.File.filename() ? named : stem;
            list.push_back(std::move(found));
        }
        std::stable_sort(list.begin(), list.end(), [](const Preset& a, const Preset& b) {
            return std::lexicographical_compare(a.Name.begin(), a.Name.end(), b.Name.begin(), b.Name.end(), [](char x, char y) {
                return std::tolower((unsigned char)x) < std::tolower((unsigned char)y); });
        });
        for (int i = 0; i < 6; ++i) if (Preset old; ReadNumbered(i, old)) list.push_back(std::move(old));
    }
    const std::vector<Preset>& List() const { return list; }
    int IndexOf(const std::filesystem::path& file) const {
        for (unsigned i = 0; i < list.size(); ++i) if (list[i].File == file) return int(i);
        return -1;
    }
    // A name which would write over a file, also one of a name that only looks different to a reader
    bool Taken(std::string_view name) const {
        std::error_code ec;
        return !folder.empty() && std::filesystem::exists(PathOf(name), ec);
    }
    // Its place in the list, or -1 if it could not be written
    int Save(std::string_view name, const Layout& rules) {
        const std::string called(PresetText::Trim(name));
        if (root.empty() || called.empty() || rules.Mq != master) return -1;
        const auto target = PathOf(called);
        return Write(target, called, rules) ? (Open(root, master), IndexOf(target)) : -1;
    }
    bool Replace(unsigned index, const Layout& rules) {
        if (index >= list.size() || rules.Mq != master) return false;
        const auto entry = list[index];
        // A numbered one becomes a file of its own name.
        const bool numbered = entry.File.parent_path() != folder;
        if (numbered && Taken(entry.Name)) return false;
        if (!Write(numbered ? PathOf(entry.Name) : entry.File, entry.Name, rules)) return false;
        std::error_code ec;
        if (numbered) std::filesystem::remove(entry.File, ec);
        Open(root, master);
        return true;
    }
    bool Erase(unsigned index) {
        if (index >= list.size()) return false;
        std::error_code ec;
        if (!std::filesystem::remove(list[index].File, ec) || ec) return false;
        Open(root, master);
        return true;
    }

private:
    bool Write(const std::filesystem::path& target, const std::string& name, const Layout& rules) const {
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        auto tmp = target;
        tmp += ".tmp";
        std::ofstream out(tmp, std::ios::trunc | std::ios::binary);
        out << PresetText::Write(name, rules);
        out.close();
        if (out) std::filesystem::rename(tmp, target, ec);
        if (out && !ec) return true;
        std::filesystem::remove(tmp, ec);
        return false;
    }
};

} // namespace Oot3dA32Window::Randomizer
