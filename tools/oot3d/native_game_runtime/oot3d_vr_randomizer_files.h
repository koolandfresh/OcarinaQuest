#pragma once
#include "oot3d_vr_randomizer_awards.h"
#include "oot3d_vr_randomizer_encounters.h"
#include "oot3d_vr_randomizer_gates.h"
#include "oot3d_vr_randomizer_grants.h"
#include "oot3d_vr_randomizer_plan.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace Oot3dA32Window::Randomizer {

// Like play time, these live beside the six files. Never reuse VR preferences as seed storage.
// Bind to the player name as well as the bank and slot. No native save bytes are reserved or altered.
using Name = std::array<uint16_t, 8>;
struct Adventure {
    uint32_t Seed = 0;
    Name Player{};
    unsigned Pool = DefaultPool;
    Rewards Items{};
    bool Broken = false;
    unsigned Excluded = 0, Starter = 0;
    uint64_t Extras = 0;
    Settings::Values Rules{};
    Settings::Marks Shut{};
    // Where the full item pool put everything. Items is for the early chests.
    Placement Placed{};
    // The rules as the player chose them
    Layout Chosen(bool mq) const { return {mq, Pool, Excluded, Starter, Extras, Rules, Shut}; }
    Layout ForPlay(bool mq) const {
        Layout world = Chosen(mq);
        // Opening and Store both require the rules to be playable before publishing a slot.
        ResolveStarting(world, Seed);
        return world;
    }
    bool Full() const { return Rules.Full(); }
    bool Matches(const Name& name) const { return Seed && !Broken && Player == name; }
    bool Unreadable(const Name& name) const { return Broken || (Seed && Player != name); }
};

// The oldest record format able to hold these rules. Older builds reject
// what they cannot play, so a record never claims more than it uses.
constexpr const char* RecordFormat(const Layout& l) {
    return !l.Rules.Empty() ? "OQ14" : (l.Extras & Starting::GameplayMask) ? "OQ13" : l.Extras ? "OQ12" :
           (l.Starter & ~StarterMask) ? "OQ11" : l.Starter ? "OQ10" :
           (l.Excluded || (l.Pool & TimeMask)) ? "OQ9" : (l.Pool & ~OQ7Options) ? "OQ8" :
           (l.Pool & ~OQ6Options) ? "OQ7" : (l.Pool & ~OQ5Options) ? "OQ6" : (l.Pool & ~OQ4Options) ? "OQ5" :
           (l.Pool & (DungeonGear | VillageDoors | RanchDoors)) ? "OQ4" : (l.Pool & Travel) ? "OQ3" : "OQ2";
}

// Told apart from a damaged file, since nothing else could show a changed item.
inline std::string Checksum(std::string_view text) {
    uint32_t hash = 0x811c9dc5U;
    for (unsigned char c : text) hash = (hash ^ c) * 0x01000193U;
    return Settings::Hex4(hash >> 16) + Settings::Hex4(hash & 0xffffU);
}

class Files {
    std::filesystem::path directory;
    std::array<Adventure, 6> entries{};

    // A record written by Line, whatever its format.
    static bool Read(const std::string& text, int slot, Adventure& entry) {
        std::istringstream in(text);
        std::string format, extra, items;
        int index;
        if (!(in >> format >> index >> entry.Seed) || index != slot) return false;
        if (format == "OQ14") {
            std::string rules, shut;
            if (!(in >> entry.Pool >> entry.Excluded >> entry.Starter >> entry.Extras >> rules >> shut >> items) ||
                !Settings::Parse(rules, entry.Rules) || !Settings::Parse(shut, entry.Shut)) return false;
        } else if (format == "OQ12" || format == "OQ13") {
            const bool gameplay = format == "OQ13";
            if (!(in >> entry.Pool >> entry.Excluded >> entry.Starter >> entry.Extras) || !entry.Extras ||
                gameplay != bool(entry.Extras & Starting::GameplayMask)) return false;
        } else if (format == "OQ11" || format == "OQ10" || format == "OQ9" || format == "OQ8" || format == "OQ7" || format == "OQ6" || format == "OQ5" || format == "OQ4" || format == "OQ3" || format == "OQ2") {
            if (!(in >> entry.Pool) || (format == "OQ2" && entry.Pool > ItemsOnly) ||
                (format == "OQ4" && entry.Pool > OQ4Options) ||
                (format == "OQ5" && entry.Pool > OQ5Options) ||
                (format == "OQ6" && entry.Pool > OQ6Options) ||
                ((format == "OQ10" || format == "OQ11") && (!(in >> entry.Excluded >> entry.Starter) ||
                 !entry.Starter || (format == "OQ11") != bool(entry.Starter & ~StarterMask))) ||
                (format == "OQ9" && !(in >> entry.Excluded)) ||
                (format == "OQ8" && entry.Pool > OQ8Options) ||
                (format == "OQ7" && entry.Pool > OQ7Options) ||
                (format == "OQ3" && entry.Pool > (ItemsOnly | ForestDoors | MoveHome))) return false;
        } else if (format != "OQ1") return false;
        for (auto& unit : entry.Player) in >> unit;
        if (!in) return false;
        const bool mq = slot >= 3;
        if (format == "OQ14") {
            // The items were proved when the file was made. Later rules never judge them again.
            const auto end = text.rfind(' ');
            if (!(in >> extra) || end == std::string::npos || extra != Checksum(std::string_view(text).substr(0, end))) return false;
            if (entry.Full()) {
                Layout rules = entry.Chosen(mq);
                return !(in >> extra) && Playable(rules, entry.Seed) && Logic::Parse(items, mq, entry.Placed);
            }
            if (items != "-") return false;
        }
        return !(in >> extra) && Generate(entry.Chosen(mq), entry.Seed, entry.Items);
    }
    static std::string Line(int slot, const Adventure& entry) {
        const auto chosen = entry.Chosen(slot >= 3);
        const bool extended = entry.Excluded || (entry.Pool & TimeMask), settings = !entry.Rules.Empty();
        std::ostringstream out;
        out << RecordFormat(chosen) << ' ' << slot << ' ' << entry.Seed << ' ' << entry.Pool;
        if (extended || entry.Starter || entry.Extras || settings) out << ' ' << entry.Excluded;
        if (entry.Starter || entry.Extras || settings) out << ' ' << entry.Starter;
        if (entry.Extras || settings) out << ' ' << entry.Extras;
        if (settings) out << ' ' << Settings::Text(entry.Rules) << ' ' << Settings::Text(entry.Shut) << ' '
                          << (entry.Placed.Empty() ? "-" : Text(entry.Placed));
        for (auto unit : entry.Player) out << ' ' << unit;
        auto text = out.str();
        if (settings) text += ' ' + Checksum(text);
        return text;
    }

    std::filesystem::path Path(int slot) const {
        return directory / ("ocarinaquest_randomizer_" + std::to_string(slot) + ".txt");
    }

public:
    void Open(const std::filesystem::path& folder) {
        if (folder.empty() || folder == directory) return;
        directory = folder;
        entries = {};
        for (int i = 0; i < 6; ++i) {
            std::error_code ec;
            auto& entry = entries[i];
            auto path = Path(i);
            // Only a missing primary permits recovery. A corrupt or mismatched
            // record must still block Start and Copy, even with a valid backup.
            if (!std::filesystem::exists(path, ec) && !ec) {
                path.replace_extension(".bak");
                if (!std::filesystem::exists(path, ec) && !ec) {
                    // Newly created shuffled slots must not silently revert to
                    // vanilla if both copies of their rules go missing.
                    path.replace_extension(".required");
                    entry.Broken = std::filesystem::exists(path, ec) || bool(ec);
                    continue;
                }
            }
            entry.Broken = true;
            if (ec) continue;
            std::ifstream in(path);
            std::string text;
            std::getline(in, text);
            if (!text.empty() && text.back() == '\r') text.pop_back();
            // One line and nothing after it
            if (in.fail() || (in >> std::ws && !in.eof())) continue;
            Adventure read;
            if (!Read(text, i, read)) { entry.Seed = read.Seed; continue; }
            entry = std::move(read);
            entry.Broken = false;
        }
    }

    const Adventure& operator[](int i) const { return entries.at(i); }

    bool Store(int slot, uint32_t seed, const Name& player, unsigned pool = DefaultPool, unsigned excluded = 0, unsigned starter = 0,
               uint64_t extras = 0, const Settings::Values& rules = {}) {
        Adventure entry{seed, player, pool};
        entry.Excluded = excluded;
        entry.Starter = starter;
        entry.Extras = extras;
        entry.Rules = rules;
        return Store(slot, std::move(entry));
    }
    // A game of the full item pool comes with its items placed. No seed clears the slot.
    bool Store(int slot, Adventure update) {
        if (directory.empty() || slot < 0 || slot >= 6) return false;
        auto path = Path(slot);
        std::error_code ec;
        auto& current = entries[slot];
        auto backup = path;
        backup.replace_extension(".bak");
        auto marker = path;
        marker.replace_extension(".required");
        if (!update.Seed) {
            if (!current.Seed && !current.Broken) return true;
            std::filesystem::remove(backup, ec);
            if (ec) return false;
            std::filesystem::remove(path, ec);
            if (ec) return false;
            std::filesystem::remove(marker, ec);
            if (ec) return false;
            current = {};
            return true;
        }
        const auto seed = update.Seed;
        update.Broken = false;
        if (update.Full()) {
            Layout rules = update.Chosen(slot >= 3);
            if (update.Placed.Empty() || !Playable(rules, seed)) return false;
        } else {
            update.Placed = {};
            if (!Generate(update.Chosen(slot >= 3), seed, update.Items)) return false;
        }
        auto tmp = path;
        tmp += ".tmp";
        std::ofstream out(tmp, std::ios::trunc);
        out << Line(slot, update) << '\n';
        out.close();
        if (!out) return false;
        // Retire an old slot's backup before publishing a different seed.
        if (std::filesystem::exists(backup, ec)) {
            if (std::filesystem::exists(path, ec)) std::filesystem::remove(backup, ec);
            else if (!ec) std::filesystem::rename(backup, path, ec);
        }
        if (ec) return false;
        std::filesystem::rename(tmp, path, ec);
        if (ec) return false;
        current = std::move(update);
        std::ofstream guard(marker, std::ios::trunc);
        guard << "Keep the seed file with this adventure.\n";
        guard.close();
        if (!guard) std::fprintf(stderr, "TRIAEVUM_VR randomizer: slot %d guard unavailable\n", slot);
        // A backup failure must not undo a successfully committed primary.
        std::filesystem::copy_file(path, tmp, ec);
        if (!ec) std::filesystem::rename(tmp, backup, ec);
        if (ec) std::fprintf(stderr, "TRIAEVUM_VR randomizer: slot %d backup unavailable\n", slot);
        std::fprintf(stderr, "TRIAEVUM_VR randomizer: slot %d seed %u validated and stored\n", slot, seed);
        return true;
    }
};

inline Files Adventures;

// The room can be loaded before the first settings update. Use the live SaveContext,
// including its game mode, never the last file viewed in the menu.
template<class Bus>
const Adventure* Active(Bus& bus, uint8_t& mq) {
    constexpr uint32_t save = 0x00587958;
    uint32_t mode, slot;
    if (!bus.Read32(save + 0x14e4, &mode) || mode != 0 || !bus.Read32(save + 0x14dc, &slot) || slot >= 3 ||
        !bus.Read8(save + 14, &mq)) return nullptr;
    const auto& adventure = Adventures[slot + (mq ? 3 : 0)];
    if (!adventure.Seed || adventure.Broken) return nullptr;
    Name name{};
    for (unsigned i = 0; i < name.size(); ++i)
        if (!bus.Read16(save + 0x1c + 2*i, &name[i])) return nullptr;
    return adventure.Matches(name) ? &adventure : nullptr;
}

// EU Health_ChangeBy. Leave healing, scripted costs and other actors
// alone. Native Master Quest and Double Defence modifiers run afterwards.
template<class Bus>
void ApplyDamage(Bus& bus, uint32_t caller, uint32_t& delta) {
    if (int32_t(delta) >= 0 || (caller != 0x0035D3A4U && caller != 0x0035DAF4U &&
        caller != 0x003CF3B0U && caller != 0x004C023CU)) return;
    uint8_t mq = 0;
    const auto* file = Active(bus, mq);
    if (!file) return;
    // Cap before the native signed 16-bit multiply. 640 still defeats
    // 20 hearts with Double Defence on a Normal file.
    const unsigned amount = std::min(640U, 0U - delta);
    switch (Starting::DamageIndex(file->Extras)) {
    case 0: delta = 0U - ((amount + 1) / 2); break;
    case 2: delta = 0U - 2 * amount; break;
    case 3: delta = 0U - 4 * amount; break;
    case 4: delta = 0U - 640U; break;
    }
}

// The drop helpers normally convert type 3 to a green rupee (type 0)
// at full health. Apply the same substitution to those spawns regardless
// of health. Scene actors and chest awards have different callers.
template<class Bus>
void ApplyHeroMode(Bus& bus, uint32_t caller, uint32_t sp) {
    if (caller != 0x353628U && caller != 0x36E04CU && caller != 0x37486CU &&
        caller != 0x3749B8U && caller != 0x3E2778U) return;
    uint32_t params = 0;
    if (!sp || !bus.Read32(sp + 8, &params) || (params & 0xff) != 3) return;
    uint8_t mq = 0;
    const auto* file = Active(bus, mq);
    if (file && (file->Extras & Starting::HeroMode))
        (void)bus.Write32(sp + 8, params & ~0xffU);
}

// Observe real upgrades only. Re-baseline on play initialization so loading
// an existing wallet or changing files cannot grant money.
class WalletRefills {
    const Adventure* file = nullptr;
    uint32_t seed = 0, level = 0;
    static constexpr uint32_t save = 0x00587958;
public:
    template<class Bus>
    void Begin(Bus& bus) {
        uint8_t mq;
        uint32_t upgrades;
        file = Active(bus, mq);
        if (!file || !(file->Starter & MaxRupees) || !bus.Read32(save + 0xb8, &upgrades)) {
            file = nullptr;
            return;
        }
        seed = file->Seed;
        level = (upgrades >> 12) & 3;
    }

    template<class Bus>
    void Update(Bus& bus) {
        uint32_t upgrades;
        if (!file || !bus.Read32(save + 0xb8, &upgrades)) return;
        const unsigned current = (upgrades >> 12) & 3;
        if (current == level) return;
        uint8_t mq;
        if (current < level || file != Active(bus, mq) ||
            file->Seed != seed || !(file->Starter & MaxRupees)) {
            file = nullptr;
            return;
        }
        const uint16_t capacity = current == 1 ? 200 : current == 2 ? 500 : 999;
        uint16_t money;
        if (bus.Read16(save + 0x48, &money) && (money >= capacity || bus.Write16(save + 0x48, capacity)))
            level = current;
    }
};
inline WalletRefills Wallet;

// Where a game starts, for one of the two usual places
inline uint16_t FirstSpawn(const Adventure& file, uint16_t entrance) {
    for (const auto& turn : file.Placed.Turns)
        if (Ways[turn.Way].Kind == WayKind::Spawn && Ways[turn.Way].Index == entrance) return Ways[turn.As].Index;
    return entrance;
}

// The quest item bit of a stone or a medallion
constexpr uint32_t RewardBit(uint16_t item) {
    constexpr uint16_t order[] = {Logic::Item::Forest_Medallion, Logic::Item::Fire_Medallion, Logic::Item::Water_Medallion,
                                  Logic::Item::Spirit_Medallion, Logic::Item::Shadow_Medallion, Logic::Item::Light_Medallion};
    for (unsigned i = 0; i < std::size(order); ++i) if (order[i] == item) return 1U << i;
    return item == Logic::Item::Kokiri_Emerald ? 1U << 18 : item == Logic::Item::Goron_Ruby ? 1U << 19 : item == Logic::Item::Zora_Sapphire ? 1U << 20 : 0;
}

// File select sees the vanilla placeholder until the first save after the randomized opening.
constexpr bool FreshOpening(uint32_t entrance, uint32_t age, uint32_t movie) {
    return entrance == 0xbb && age == 1 && movie == 0xfff1;
}

// Called before the EUR game selects the play scene. No edits to disk.
template<class Bus>
void ApplyOpening(Bus& bus) {
    Wallet.Begin(bus);
    constexpr uint32_t save = 0x00587958;
    uint32_t entrance, age, movie;
    uint8_t mq = 0;
    if (const auto* playing = Active(bus, mq)) Gates::OnLoad(bus, playing->Rules, playing->Seed, mq != 0);
    if (!bus.Read32(save, &entrance) || !bus.Read32(save + 4, &age) ||
        !bus.Read32(save + 8, &movie) || !FreshOpening(entrance, age, movie)) return;
    const auto* file = Active(bus, mq);
    if (!file) return;
    const auto rules = file->ForPlay(mq != 0);
    const unsigned pool = rules.Pool;
    const bool adult = StartsAdult(file->Seed, pool);
    auto start = StartPoint(file->Seed, pool);
    // The opening movie is for Link's own bed.
    const auto first = FirstSpawn(*file, start.entrance);
    const bool moved = first != start.entrance, outside = start.scene != 52 || moved;
    start.entrance = first;
    const unsigned starter = rules.Starter;
    const auto extras = rules.Extras;
    // Keys, maps and compasses which the rules hand over, by dungeon
    std::array<uint8_t, 20> keys{}, held{};
    uint32_t rewards = 0;
    if (file->Full()) {
        for (const auto& [item, count] : Logic::GivenAtStart(rules, file->Seed, &file->Placed)) {
            const auto award = AwardOf(item);
            if (Logic::Items[item].Kind == Logic::RewardItem) rewards |= RewardBit(item);
            if (award.Do == Effect::Key) keys[award.Area] = uint8_t(keys[award.Area] + count);
            if (award.Do == Effect::Guide) held[award.Area] |= award.Id;
        }
    } else {
        keys[7] = uint8_t(Settings::ShadowKeys(Settings::ShortcutMask(rules.Rules, file->Seed, mq != 0)));
        for (unsigned i = 0; i < 10; ++i)
            held[i] = (Policy(starter, MapShift) == StartWithGuide ? MapBit : 0) | (Policy(starter, CompassShift) == StartWithGuide ? CompassBit : 0);
    }
    const bool given = keys != decltype(keys){} || held != decltype(held){} || rewards;
    if (!adult && !outside && !extras && !starter && !given && !(pool & (SkipIntro | StartShield | StartRupees | ForestStart | TimeMask))) return;
    // Prepare all edits before publishing any of them. A failed read or
    // write must not leave a child holding adult gear, or vice versa.
    struct Edit { uint32_t At, Old, Value; bool Wide; };
    std::array<Edit, 80> edits{};
    unsigned n = 0;
    const auto half = [&](uint32_t offset, uint16_t keep, uint16_t add) {
        uint16_t old;
        if (!bus.Read16(save + offset, &old)) return false;
        edits[n++] = {save + offset, old, uint16_t((old & keep) | add), false};
        return true;
    };
    if ((pool & TimeMask) && !half(0x0c, 0, uint16_t(OpeningTime(file->Seed, pool).minutes * 65536U / 1440U))) return;
    if ((pool & StartRupees) || (starter & MaxRupees)) {
        uint16_t cash;
        if (!bus.Read16(save + 0x48, &cash)) return;
        const unsigned amount = (starter & MaxRupees) ? Starting::Capacity(extras) : 50;
        if (cash < amount) edits[n++] = {save + 0x48, cash, amount, false};
    }
    // One byte for each dungeon. The small keys are 0xff until it has had any.
    for (unsigned i = 0; i < keys.size(); i += 2) {
        const auto pair = [&](const auto& list) { return uint16_t(list[i] | list[i + 1] << 8); };
        if (pair(held) && !half(0xc0 + i, 0xffff, pair(held))) return;
        if (pair(keys) && !half(0xd4 + i, uint16_t((keys[i] ? 0 : 0xff) | (keys[i + 1] ? 0 : 0xff00)), pair(keys))) return;
    }
    const uint16_t owned = OwnedAtStart(starter) | Starting::Gear(extras) | (adult ? 2 : 0) | ((pool & StartShield) ? 0x10 : 0);
    if (owned && !half(0xb6, 0xffff, owned)) return;
    if (const auto quest = QuestAtStart(starter) | rewards) {
        uint32_t old;
        if (!bus.Read32(save + 0xbc, &old)) return;
        edits[n++] = {save + 0xbc, old, old | quest, true};
    }
    const auto level = [&](Starting::Field item) { return item.Get(extras); };
    if (level(Starting::Hearts)) {
        const auto hp = uint16_t(16 * Starting::HeartCount(extras));
        if (!half(0x42, 0, hp) || !half(0x44, 0, hp)) return;
    }
    const unsigned magic = level(Starting::Magic);
    const bool defense = level(Starting::Defense);
    if (magic && (!half(0x46, 0, uint16_t(magic | (48U*magic << 8))) || !half(0x4e, 0xff00, 1))) return;
    if ((magic == 2 || defense) && !half(0x50, 0xffff, (magic == 2 ? 1 : 0) | (defense ? 0x100 : 0))) return;
    if (defense && !half(0xe6, 0x00ff, 20U << 8)) return;
    const unsigned blade = level(Starting::TwoHanded);
    if (blade && (!half(0x4a, 0, 8) || !half(0x52, 0xff00, blade == 2 ? 1 : 0))) return;
    // Inventory bytes, including the separate 3DS boot slots. Combine both
    // bytes of each edit before writing, preserving any untouched neighbour.
    std::array<uint16_t, 13> ids{}, idMasks{};
    std::array<uint16_t, 8> counts{}, countMasks{};
    const auto pack = [](auto& data, auto& masks, unsigned slot, unsigned value) {
        const unsigned shift = (slot & 1U) * 8;
        data[slot/2] |= uint16_t(value << shift);
        masks[slot/2] |= uint16_t(0xffU << shift);
    };
    for (unsigned i = 0; i < 6; ++i)
        if (starter & (1U << (18+i))) {
            const unsigned slot = 4 + 6*(i/2) + (i%2);
            pack(ids, idMasks, slot, slot + (slot >= 10 ? 2 : 0));
        }
    if (level(Starting::Boots)) pack(ids, idMasks, 24, 0x45);
    if (starter & (1U << 16)) pack(ids, idMasks, 25, 0x46);
    if (level(Starting::Ocarina)) pack(ids, idMasks, 7, 6 + level(Starting::Ocarina));
    if (level(Starting::Hook)) pack(ids, idMasks, 9, 9 + level(Starting::Hook));
    if (level(Starting::Chus)) { pack(ids, idMasks, 8, 9); pack(counts, countMasks, 8, 20); }
    if (level(Starting::Beans)) { pack(ids, idMasks, 14, 16); pack(counts, countMasks, 14, 10); }
    if (level(Starting::Boom)) pack(ids, idMasks, 12, 14);
    if (level(Starting::Lens)) pack(ids, idMasks, 13, 15);
    if (level(Starting::Hammer)) pack(ids, idMasks, 15, 17);

    // The game's bag tables are indexed by upgrade, not inventory slot.
    // Sticks and nuts have a base capacity plus two optional upgrades.
    const unsigned bags[] = {level(Starting::Bow), level(Starting::Bombs), level(Starting::Strength),
                             level(Starting::Scale), level(Starting::Wallet), level(Starting::Sling),
                             level(Starting::Sticks) + bool(level(Starting::Sticks) || (starter & Consumables)),
                             level(Starting::Nuts) + bool(level(Starting::Nuts) || (starter & Consumables))};
    constexpr int ammoSlot[] = {3, 2, -1, -1, -1, 6, 0, 1};
    uint32_t old = 0, upgrades = 0;
    bool changing = false;
    for (unsigned bag = 0; bag < std::size(bags); ++bag) {
        if (!bags[bag]) continue;
        if (!changing) {
            if (!bus.Read32(save + 0xb8, &old)) return;
            upgrades = old;
            changing = true;
        }
        uint8_t shift;
        if (!bus.Read8(0x53cb1c + bag, &shift) || shift > 29) return;
        const unsigned mask = bag == 4 ? 3 : 7;
        const auto amount = std::max((upgrades >> shift) & mask, bags[bag]);
        if (amount > 3) return;
        upgrades = (upgrades & ~(mask << shift)) | (amount << shift);
        if (ammoSlot[bag] < 0) continue;
        uint16_t capacity;
        if (!bus.Read16(0x53cbe4 + 2*(4*bag + amount), &capacity) || !capacity || capacity > 99) return;
        const unsigned slot = unsigned(ammoSlot[bag]);
        pack(ids, idMasks, slot, slot);
        pack(counts, countMasks, slot, capacity);
    }
    if (changing) edits[n++] = {save + 0xb8, old, upgrades, true};
    for (unsigned i = 0; i < ids.size(); ++i)
        if (idMasks[i] && !half(0x8c + 2*i, uint16_t(~idMasks[i]), ids[i])) return;
    for (unsigned i = 0; i < counts.size(); ++i)
        if (countMasks[i] && !half(0xa6 + 2*i, uint16_t(~countMasks[i]), counts[i])) return;
    // En_Sa's balcony scene would carry the player back to the house.
    if ((outside || adult) && !half(0xf10, 0xffff, 1)) return;
    if (adult) {
        if (!half(0x80, 0xff00, 0x3c) ||
            !half(0x8a, 0xff00, 2)) return;
        edits[n++] = {save + 4, age, 0, true};
    }
    if (outside || adult || (pool & (SkipIntro | TimeMask))) edits[n++] = {save + 8, movie, 0, true};
    if (outside) edits[n++] = {save, entrance, start.entrance, true};
    const auto write = [&](const Edit& e, uint32_t value) {
        return e.Wide ? bus.Write32(e.At, value) : bus.Write16(e.At, uint16_t(value));
    };
    for (unsigned i = 0; i < n; ++i) {
        if (write(edits[i], edits[i].Value)) continue;
        while (i) { --i; (void)write(edits[i], edits[i].Old); }
        return;
    }
    std::fprintf(stderr, "TRIAEVUM_VR randomizer: opening rules %x, layout %u, entrance %04x, %s\n",
                 pool, unsigned(mq), unsigned(start.entrance),
                 adult ? "adult" : "child");
}

// One of Gates::Hooks
template<class Bus>
void ApplyGate(Bus& bus, uint32_t pc) {
    uint8_t mq;
    const auto* file = Active(bus, mq);
    Gates::Ask(bus, pc, file ? &file->Rules : nullptr, file ? file->Seed : 0);
}

// Only the initial adult phase of an explicitly randomized file has this
// return route. After the Light Medallion the game's pedestal owns time travel.
template<class Bus>
bool CanReturnAsChild(Bus& bus) {
    constexpr uint32_t save = 0x00587958;
    uint8_t mq;
    const auto* file = Active(bus, mq);
    uint32_t age, quest;
    uint16_t events;
    if (!file || !StartsAdult(file->Seed, file->Pool) || !bus.Read32(save + 4, &age) || age != 0) return false;
    // The medallion can be anywhere in the full pool. There the sword's own flag tells.
    return file->Full() ? bus.Read16(save + 0xef4, &events) && !(events & 0x20U) : bus.Read32(save + 0xbc, &quest) && !(quest & 0x20U);
}
template<class Process>
bool ReturnToChild(Process& process) {
    auto& m = process.Memory();
    uint32_t play, pending, accepted = 0;
    uint16_t scene;
    uint8_t kind, running, previous, transition;
    if (!CanReturnAsChild(m) || !m.Read32(0x005043e0U, &play) || !play ||
        !m.Read8(play + 0x100, &kind) || kind != 3 || !m.Read8(play + 0x101, &running) || running != 2 ||
        !m.Read16(play + 0x104, &scene) || !ReturnArea(scene) ||
        !m.Read8(play + 0x5c2d, &transition) || transition ||
        !m.Read32(0x0050bb58U, &pending) || pending ||
        !m.Read8(play + 0x5c00, &previous)) return false;
    // The native transition changes age but retains adult buttons on a file
    // which has never visited the pedestal. Restore the fresh child's loadout.
    // Keep every acquired inventory item, removing only the loaned Master Sword.
    constexpr uint32_t save = 0x00587958U;
    constexpr unsigned offsets[] = {0x80, 0x82, 0x84, 0x86, 0x88, 0x8a, 0xb6};
    uint16_t before[std::size(offsets)]{};
    for (unsigned i = 0; i < std::size(offsets); ++i)
        if (!m.Read16(save + offsets[i], &before[i])) return false;
    const uint16_t child[] = {0xffff, 0xffff, 0xffff, 0xffff, uint16_t(before[4] | 0xff),
                              0x1100, uint16_t(before[6] & ~2U)};
    unsigned written = 0;
    const auto rollback = [&] {
        while (written) {
            --written;
            m.Write16(save + offsets[written], before[written]);
        }
        m.Write8(play + 0x5c00, previous);
    };
    if (!m.Write8(play + 0x5c00, 1)) return false;
    for (; written < std::size(offsets); ++written) {
        if (!m.Write16(save + offsets[written], child[written])) {
            rollback();
            return false;
        }
    }
    std::string error;
    const std::array<uint32_t, 3> args{play, 0xbbU, 20U};
    if (!process.InvokeFunctionWithResult(0x003348E8U, args, 0x60000000U, &accepted, &error) || !accepted) {
        rollback();
        return false;
    }
    const std::array<uint32_t, 1> prepare{play};
    (void)process.InvokeFunction(0x0035DA3CU, prepare, 0x60000000U, &error);
    return true;
}

struct Tracker {
    bool ReturnAsChild = false;
    unsigned Excluded = 0, Starter = 0;
    uint64_t Extras = 0;
    unsigned Pool = DefaultPool;
    Settings::Values Rules{};
    Settings::Marks Shut{};
    uint32_t Seed = 0;
    bool Mq = false;
    Layout Chosen() const { return {Mq, Pool, Excluded, Starter, Extras, Rules, Shut}; }
    static constexpr unsigned Scenes[] = {85, 40, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    struct Count { unsigned Opened = 0, Total = 0; };
    std::array<Count, std::size(Scenes)> Areas{};
    // A hint points to an area, leaving the exact chest for the player to find.
    std::array<int, 8> Hints{-1, -1, -1, -1, -1, -1, -1, -1};
    unsigned Opened = 0, Total = 0;
    // The full item pool counts by the reference's areas instead.
    std::vector<Count> Regions;
    // What else Link knows: goals, what is counted, and what maps and compasses told him
    std::vector<std::pair<std::string, std::string>> Facts;
};

template<class Bus>
Tracker ReadTracker(Bus& bus, uint32_t play, int scene) {
    uint8_t mq = 0;
    const auto* file = Active(bus, mq);
    if (!file || !play) return {};
    Tracker t{};
    t.Seed = file->Seed;
    t.ReturnAsChild = ReturnArea(scene) && CanReturnAsChild(bus);
    t.Pool = file->Pool;
    t.Excluded = file->Excluded;
    t.Starter = file->Starter;
    t.Extras = file->Extras;
    t.Rules = file->Rules;
    t.Shut = file->Shut;
    t.Mq = mq != 0;
    if (file->Full()) return t;
    const auto world = file->ForPlay(t.Mq);
    for (unsigned a = 0; a < t.Areas.size(); ++a) {
        const unsigned region = Tracker::Scenes[a];
        // The current room's treasure bits are committed to SaveContext on exit.
        uint32_t flags = 0;
        if (!bus.Read32(scene == int(region) ? play + 0x2238U : 0x00587958U + 0xecU + region * 28, &flags)) return {};
        for (unsigned i = 0; i < world.Size(); ++i) {
            const Chest c = world[i];
            if (c.Scene != region || (i < world.SupplyStart() && !(Group(c.Item()) & world.Pool))) continue;
            ++t.Areas[a].Total;
            ++t.Total;
            if (flags & (1U << (c.Params & 31))) {
                ++t.Areas[a].Opened;
                ++t.Opened;
            } else {
                for (unsigned k = 0; k < t.Hints.size(); ++k)
                    if (!GrantedAtStart(world.Extras, file->Items[i]) && Ability(file->Items[i]) == (1U << k)) t.Hints[k] = int(a);
            }
        }
    }
    return t;
}

// Work on the scene's own exit list before the native command resolves it.
// Check the complete original signature before any write. The two Link's
// house exits share one return. Keep the interior destination's spawn.
template<class Bus, std::size_t N>
void EditPairs(Bus& bus, uint32_t exits, uint16_t scene, uint16_t exterior,
               const std::array<Door, N>& doors, const DoorPlan<N>& plan,
               const std::array<uint16_t, N>* regions = nullptr) {
    if (!plan.Valid()) return;
    struct Edit { uint32_t At; uint16_t Before, After; };
    static_assert(N >= 2);
    std::array<Edit, N> edits{};
    unsigned n = 0;
    for (unsigned i = 0; i < N; ++i) {
        const auto& door = doors[i];
        if (scene == (regions ? (*regions)[i] : exterior)) {
            edits[n++] = {exits + 2 * door.Index, door.In, doors[plan.Inside[i]].In};
        } else if (scene == door.Scene) {
            const auto back = doors[plan.Outside(i)].Out;
            edits[n++] = {exits, door.Out, back};
            if (scene == 52) edits[n++] = {exits + 2, door.Out, back};
        }
    }
    for (unsigned i = 0; i < n; ++i) {
        uint16_t value;
        if (!bus.Read16(edits[i].At, &value) || value != edits[i].Before) return;
    }
    for (unsigned i = 0; i < n; ++i) {
        const auto& e = edits[i];
        if (e.Before == e.After) continue;
        if (!bus.Write16(e.At, e.After)) {
            while (i) {
                const auto& prior = edits[--i];
                if (prior.Before != prior.After) bus.Write16(prior.At, prior.Before);
            }
            return;
        }
        std::fprintf(stderr, "TRIAEVUM_VR randomizer: scene %u door %04X to %04X\n",
                     unsigned(scene), unsigned(e.Before), unsigned(e.After));
    }
}

template<class Bus>
void ApplyExits(Bus& bus, uint32_t file, uint32_t play, uint32_t command) {
    uint16_t scene;
    if (!bus.Read16(play + 0x104, &scene)) return;
    const bool forest = scene == 85 || scene == 52 || (scene >= 38 && scene <= 41);
    const bool village = scene == 82 || scene == 42 || scene == 55 || scene == 80;
    const bool ranch = scene == 99 || scene == 76 || scene == 54;
    const bool lake = scene == 87 || scene == 56;
    if (!forest && !village && !ranch && !lake) return;
    uint8_t mq;
    const auto* adventure = Active(bus, mq);
    uint32_t offset;
    if (!adventure || !(adventure->Pool & TravelRules) || !bus.Read32(command + 4, &offset)) return;
    const auto pool = adventure->Pool;
    if (forest && !(pool & (ForestDoors | MoveHome | CrossDoors))) return;
    if (!forest && !(pool & (MixedDoors | VillageDoors | RanchDoors))) return;
    std::array<Door, AllInteriors.size()> doors{};
    std::array<uint16_t, AllInteriors.size()> regions{};
    for (unsigned i = 0; i < AllInteriors.size(); ++i) {
        doors[i] = AllInteriors[i].Route;
        regions[i] = AllInteriors[i].OutsideScene;
    }
    EditPairs(bus, file + offset, scene, 0, doors, PlanHouses(adventure->Seed, pool), &regions);
}

// The Fire Temple's door to the Boss Key, unlocked as in the reference. Nothing
// but the hammer keeps Link from it. If he finds that early, the temple's first
// key could go there, and no other key is in reach after that. The scene's list of
// doors is in place before its first room loads, and they are made from it later.
template<class Bus>
void OpenSpareDoor(Bus& bus, uint32_t play) {
    uint8_t count;
    uint32_t doors;
    if (!bus.Read8(play + 0x5b88, &count) || !bus.Read32(play + 0x5b8c, &doors)) return;
    for (unsigned i = 0; i < count; ++i) {
        uint16_t id, params;
        const uint32_t at = doors + 16*i;
        if (bus.Read16(at + 4, &id) && bus.Read16(at + 14, &params) && id == 9 && params == 0x97 &&
            bus.Write16(at + 14, 0x3f))
            std::fprintf(stderr, "TRIAEVUM_VR randomizer: spare door opened\n");
    }
}

// What a room loses with these rules
template<class Bus>
bool LeftOut(Bus& bus, const Settings::Values& rules, uint16_t scene, uint16_t id, uint16_t params) {
    constexpr uint32_t save = 0x00587958;
    uint16_t events;
    uint32_t age;
    if (!bus.Read32(save + 4, &age)) return false;
    // The heart piece above the fortress jail, which a child can now reach
    if (scene == 93 && id == 0x15 && params == 0x106) return age && rules[Settings::HideoutDoors] && rules[Settings::FortressHeart] == Settings::HeartRemoved;
    // With dungeons shuffled both ages go in by each door which they can walk up to.
    if (!rules[Settings::DungeonDoors]) return false;
    // Rocks for silver gauntlets before the Fire Temple
    if (scene == 97 && id == 0x14e && (params & 1U) && age) return true;
    // The stone over a well which has run dry
    return scene == 82 && id == 0x145 && !age && bus.Read16(save + 0xeec + 12, &events) && (events & 0x80U);
}

template<class Bus>
void ApplyRoom(Bus& bus, uint32_t file, uint32_t play, uint32_t command) {
    uint16_t scene;
    uint32_t offset;
    uint8_t mq, count;
    if (!bus.Read16(play + 0x104, &scene)) return;
    const bool early = scene <= 9 || scene == 40 || scene == 85;
    const auto* adventure = Active(bus, mq);
    if (!adventure || (!early && !adventure->Full()) || !bus.Read8(command + 1, &count) || !bus.Read32(command + 4, &offset)) return;
    const bool full = adventure->Full(), variants = early && (adventure->Pool & EnemyMask) == EnemyShuffle;
    if (scene == 4 && !mq && !(full && Logic::FarKeys(adventure->Rules))) OpenSpareDoor(bus, play);
    if (full && (adventure->Rules[Settings::DungeonDoors] || adventure->Rules[Settings::HideoutDoors])) {
        // What must not be there, left out
        unsigned kept = 0;
        for (unsigned i = 0; i < count; ++i) {
            std::array<uint32_t, 4> row;
            for (unsigned k = 0; k < 4; ++k) if (!bus.Read32(file + offset + 16*i + 4*k, &row[k])) return;
            if (LeftOut(bus, adventure->Rules, scene, uint16_t(row[0]), uint16_t(row[3] >> 16))) continue;
            for (unsigned k = 0; kept != i && k < 4; ++k) (void)bus.Write32(file + offset + 16*kept + 4*k, row[k]);
            ++kept;
        }
        if (kept != count) {
            (void)bus.Write8(command + 1, uint8_t(kept));
            std::fprintf(stderr, "TRIAEVUM_VR randomizer: scene %u, %u things left out\n", unsigned(scene), count - kept);
            count = uint8_t(kept);
        }
    }
    const auto world = adventure->ForPlay(mq != 0);
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t at = file + offset + 16*i;
        uint16_t id, x, y, z, params;
        if (!bus.Read16(at, &id) || (id != 10 && (!variants || (id != 0x13 && id != 0x1af))) || !bus.Read16(at + 2, &x) || !bus.Read16(at + 4, &y) ||
            !bus.Read16(at + 6, &z) || !bus.Read16(at + 14, &params)) continue;
        if (id != 10) {
            const auto variant = Variant(adventure->Seed, {mq, uint8_t(scene), id,
                                         int16_t(x), int16_t(y), int16_t(z), params, count});
            if (variant != params) (void)bus.Write16(at + 14, variant);
            continue;
        }
        if (full) {
            // Handover decides at the chest. Only the trap has to be known before.
            const auto* item = Logic::EntryOf(mq != 0, adventure->Placed, FindLocation(mq != 0, scene, params & 31U));
            const unsigned put = !item ? (params >> 5) & 127U :
                                 Logic::ItemCoded(item->Item) == Logic::Item::Ice_Trap ? ChestTrap : SpareRow;
            (void)bus.Write16(at + 14, uint16_t((params & 0xf01fU) | (put << 5)));
            continue;
        }
        const auto next = Replace(world, adventure->Items, {scene, params, int16_t(x), int16_t(y), int16_t(z)});
        if (next != params && bus.Write16(at + 14, next))
            std::fprintf(stderr, "TRIAEVUM_VR randomizer: scene %u chest %u assigned\n", unsigned(scene), params & 31U);
    }
}

// Actor_OfferGetItem runs each frame while Link can take an actor's item, before
// anything is marked as collected. Each call decides again from the live save.
class Awards {
    uint32_t actor = 0, last = 0;
    uint8_t item = 0;

    // Try one reward on a PC build: "01040005=82" with the check's ID and the
    // reward in hexadecimal, separated by commas. Randomizer files only.
    static uint8_t Tested(uint32_t check) {
        static const char* text = std::getenv("TRIAEVUM_VR_TEST_AWARDS");
        for (const char* at = text; at && *at;) {
            char* next;
            const auto id = std::strtoul(at, &next, 16);
            if (next == at || *next != '=') return 0;
            const auto reward = std::strtoul(at = next + 1, &next, 16);
            if (next == at) return 0;
            if (id == check) return reward < RewardEnd ? uint8_t(reward) : 0;
            at = *next == ',' ? next + 1 : nullptr;
        }
        return 0;
    }

    template<class Bus>
    static bool Read(Bus& bus, Inventory& out) {
        constexpr uint32_t save = 0x00587958;
        for (unsigned i = 0; i < std::size(out.Items); ++i)
            if (!bus.Read8(save + 0x8c + i, &out.Items[i])) return false;
        return bus.Read32(save + 0xb8, &out.Upgrades) && bus.Read16(save + 0x42, &out.HealthCapacity);
    }

public:
    // False if Link has no room for the item. The offer must then not be made.
    template<class Bus>
    bool Offer(Bus& bus, uint32_t from, uint32_t play, uint32_t& offered) {
        const auto native = int32_t(offered);
        if (!native || native > LastNativeReward || native < -LastNativeReward) return true;
        if (actor == from) actor = 0;
        uint8_t mq;
        uint16_t scene, id, flag = 0;
        const auto* file = Active(bus, mq);
        // King Zora has already moved, so nobody can read Ruto's letter. Its bottle is empty.
        if (file && native == 0x15 && file->Rules[Settings::ZoraFountain] == Settings::FountainOpen) {
            offered = 0x0f;
            return true;
        }
        if (!file || !bus.Read16(play + 0x104, &scene) || !bus.Read16(from, &id) ||
            (id == ChestActor && !bus.Read16(from + 0x1c, &flag)) ||
            (id == ItemActor && !bus.Read16(from + 0x1a8, &flag))) return true;
        if (id == ChestActor) flag &= 31;
        const auto* check = Identify(mq, scene, id, flag, native);
        if (!check) return true;
        auto reward = Tested(check->Id());
        if (!reward && check->Kind == ChestSource) {
            // ApplyRoom has already put the seed's item into the chest.
            const auto world = file->ForPlay(mq != 0);
            for (unsigned i = 0; i < world.Size() && !reward; ++i)
                if (FindLocation(mq, world[i]) == check) reward = uint8_t(-native);
        }
        Inventory save;
        if (!reward || !Read(bus, save)) return true;
        const auto give = Resolve(save, reward);
        if (last != check->Id()) {
            last = check->Id();
            std::fprintf(stderr, "TRIAEVUM_VR randomizer: check %08X, reward %02X, gives %02X\n",
                         unsigned(last), unsigned(reward), unsigned(give));
        }
        if (!give) return false;
        if (native < 0) {
            offered = 0U - give;
        } else if (give != native) {
            offered = give;
            actor = from;
            item = give;
        }
        return true;
    }

    // The game hands over a plain item without stopping if Link has it already.
    // Show a replaced one, since its giver may be waiting for the message.
    template<class Bus>
    bool Present(Bus& bus, uint32_t from, uint32_t player) {
        uint8_t pending;
        if (!actor || actor != from || !bus.Read8(player + 0x12ac, &pending) || pending != item) return false;
        actor = 0;
        return true;
    }
};
inline Awards Grants;

} // namespace Oot3dA32Window::Randomizer
