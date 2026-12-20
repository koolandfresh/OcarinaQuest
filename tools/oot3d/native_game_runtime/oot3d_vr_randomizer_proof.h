// A seed's placement, starting items and doors as a world for the rules of
// oot3d_vr_randomizer_world.h. The milestone search in _progression.h stays the
// first test. This one proves the route room by room.
#pragma once
#include "oot3d_vr_randomizer_locations.h"
#include "oot3d_vr_randomizer_progression.h"
#include "oot3d_vr_randomizer_world.h"

namespace Oot3dA32Window::Randomizer::Logic {

// The regions on both sides of the doors in AllInteriors, in the same order.
struct House { const char *Outside, *Inside; };
constexpr House Houses[] = {
    {"Kokiri Forest", "KF Know It All House"}, {"Kokiri Forest", "KF House of Twins"},
    {"Kokiri Forest", "KF Midos House"}, {"Kokiri Forest", "KF Sarias House"}, {"Kokiri Forest", "KF Links House"},
    {"Kakariko Village", "Kak Carpenter Boss House"}, {"Kakariko Village", "Kak House of Skulltula"},
    {"Lon Lon Ranch", "LLR Stables"}, {"Lake Hylia", "LH Lab"}, {"Kakariko Village", "Kak Impas House"},
    {"Lon Lon Ranch", "LLR Talons House"}
};
static_assert(std::size(Houses) == AllInteriors.size());

// A chest's native get-item number. Nothing else in the pools opens a route. A
// Deku Shield burns, so a chest with one does not count.
constexpr uint16_t ItemOf(uint8_t native) {
    switch (native) {
    case Sword: return Item::Kokiri_Sword;
    case Sling: return Item::Slingshot;
    case Bombs: return Item::Bomb_Bag;
    case Boom: return Item::Boomerang;
    case Bow: return Item::Bow;
    case Hammer: return Item::Megaton_Hammer;
    case Lens: return Item::Lens_of_Truth;
    case IronBoots: return Item::Iron_Boots;
    default: return Item::None;
    }
}

// What the chosen settings open. Choices are in the order of their lists.
inline void ApplySettings(World& world, const Randomizer::Settings::Values& rules, uint32_t seed) {
    namespace O = Randomizer::Settings;
    const bool mq = world.Rules == &MqMap;
    // The rules never ask for Closed Deku by name, only whether it is one of the others.
    constexpr uint16_t neither = 0xffff;
    constexpr uint16_t forest[] = {Value::open_forest_open, neither, Value::open_forest_closed},
        gate[] = {Value::open_kakariko_open, Value::open_kakariko_zelda, Value::open_kakariko_closed},
        door[] = {Value::open_door_of_time_open, Value::open_door_of_time_sot, Value::open_door_of_time_oot_sot,
                  Value::open_door_of_time_stones, Value::open_door_of_time_stones_sot, Value::open_door_of_time_stones_oot_sot},
        fountain[] = {Value::zora_fountain_closed, Value::zora_fountain_adult, Value::zora_fountain_open},
        fortress[] = {Value::gerudo_fortress_normal, Value::gerudo_fortress_fast, Value::gerudo_fortress_open};
    world.Settings[open_forest] = forest[O::ForestOf(rules)];
    world.Settings[open_kakariko] = gate[rules[O::KakarikoGate]];
    world.Settings[open_door_of_time] = door[rules[O::DoorOfTime]];
    world.Settings[zora_fountain] = fountain[rules[O::ZoraFountain]];
    world.Settings[gerudo_fortress] = fortress[rules[O::GerudoFortress]];
    // With King Zora out of the way there is no letter, only the bottle.
    const auto hold = [&](const char* name, uint16_t item) {
        for (unsigned i = 0; i < world.Rules->PlaceCount; ++i)
            if (!std::strcmp(world.Name(i), name)) world.Holds[i] = item;
    };
    if (rules[O::ZoraFountain] == O::FountainOpen) hold("LH Underwater Item", Item::Bottle);
    if (rules[O::GerudoFortress] != O::FortressNative) {
        for (auto name : {"Hideout 2 Torches Jail Gerudo Key", "Hideout 3 Torches Jail Gerudo Key", "Hideout 4 Torches Jail Gerudo Key"})
            hold(name, Item::None);
        if (rules[O::GerudoFortress] == O::FortressOpen) {
            hold("Hideout 1 Torch Jail Gerudo Key", Item::None);
            hold("Hideout Gerudo Membership Card", Item::None);
            world.Start[Item::Gerudo_Membership_Card] = 1;
        }
    }
    if (rules.Full()) {
        world.Settings[logic_no_night_tokens_without_suns_song] = uint16_t(rules[O::NightTokens]);
        const unsigned rooms = rules[O::Interiors];
        constexpr uint16_t heart[] = {Value::shuffle_gerudo_fortress_heart_piece_remove, Value::shuffle_gerudo_fortress_heart_piece_vanilla, neither};
        world.Settings[shuffle_interior_entrances] = rooms ? neither : uint16_t(Value::shuffle_interior_entrances_off);
        world.Settings[shuffle_hideout_entrances] = rooms && rules[O::HideoutDoors];
        world.Settings[shuffle_gerudo_fortress_heart_piece] = heart[rules[O::FortressHeart]];
        world.Settings[shuffle_dungeon_entrances] = rules[O::DungeonDoors] != 0;
        world.Settings[shuffle_overworld_entrances] = uint16_t(rules[O::OverworldDoors]);
        world.Settings[warp_songs] = uint16_t(rules[O::WarpSongs]);
        world.Settings[entrance_shuffle] = rooms || rules[O::Grottos] || rules[O::DungeonDoors] || rules[O::BossDoors] || rules[O::OverworldDoors] ||
            rules[O::RiverExit] || rules[O::OwlDrops] || rules[O::WarpSongs] || rules.Mask(O::Spawns);
        if (rooms || rules[O::OverworldDoors]) world.Settings[disable_trade_revert] = 1;
        world.Settings[free_bombchu_drops] = uint16_t(rules[O::FreeBombchus]);
        world.Settings[shuffle_pots] = rules[O::Pots] ? neither : uint16_t(Value::shuffle_pots_off);
        world.Settings[shuffle_empty_pots] = uint16_t(rules[O::EmptyPots]);
        world.Settings[shuffle_scrubs] = rules[O::Scrubs] ? neither : uint16_t(Value::shuffle_scrubs_off);
        world.Settings[shuffle_tcgkeys] = rules[O::GameKeys] == 1 ? uint16_t(Value::shuffle_tcgkeys_vanilla) : neither;
        world.Settings[shuffle_silver_rupees] = rules[O::SilverRupees] != O::SilverInPlace;
        const auto counts = O::CountsOf(rules, seed);
        constexpr uint16_t pierre[] = {Value::scarecrow_behavior_vanilla, neither, Value::scarecrow_behavior_free};
        world.Settings[skip_reward_from_rauru] = rules[O::RauruGift] ? neither : uint16_t(Value::skip_reward_from_rauru_not_free);
        world.Settings[complete_mask_quest] = uint16_t(rules[O::MaskQuest]);
        world.Settings[scarecrow_behavior] = pierre[rules[O::Scarecrow]];
        world.Settings[plant_beans] = uint16_t(rules[O::PlantBeans]);
        world.Settings[chicken_count] = counts.Cuccos;
        world.Settings[big_poe_count] = counts.Poes;
        world.Settings[blue_fire_arrows] = uint16_t(rules[O::BlueArrows]);
        if (rules[O::Scarecrow] == O::ScarecrowFree) world.Start[Item::Scarecrow_Song] = 1;
        if (rules[O::SkipRace]) world.Start[Item::Epona] = 1;
        const auto goals = O::GoalsOf(rules, seed);
        const auto is = [](O::Goal goal, O::Needs what) { return goal.What == what; };
        const auto& across = goals.Bridge;
        constexpr uint16_t first[] = {skipped_trial_Forest, skipped_trial_Fire, skipped_trial_Water, skipped_trial_Shadow,
                                      skipped_trial_Spirit, skipped_trial_Light};
        static_assert(std::size(first) == std::size(O::TrialNames));
        for (unsigned i = 0; i < std::size(first); ++i) world.Settings[first[i]] = !((goals.Trials >> i) & 1);
        world.Settings[bridge] = is(across, O::Needs::Nothing) ? Value::bridge_open : is(across, O::Needs::Stones) ? Value::bridge_stones :
            is(across, O::Needs::Medallions) ? Value::bridge_medallions : is(across, O::Needs::Rewards) ? Value::bridge_dungeons :
            is(across, O::Needs::Tokens) ? Value::bridge_tokens : is(across, O::Needs::Hearts) ? Value::bridge_hearts : Value::bridge_vanilla;
        if (is(across, O::Needs::Stones)) world.Settings[bridge_stones] = across.Count;
        if (is(across, O::Needs::Medallions)) world.Settings[bridge_medallions] = across.Count;
        if (is(across, O::Needs::Rewards)) world.Settings[bridge_rewards] = across.Count;
        if (is(across, O::Needs::Tokens)) world.Settings[bridge_tokens] = across.Count;
        if (is(across, O::Needs::Hearts)) world.Settings[bridge_hearts] = across.Count;
        const auto& key = goals.Key;
        world.Settings[shuffle_ganon_bosskey] = is(key, O::Needs::Stones) ? Value::shuffle_ganon_bosskey_stones :
            is(key, O::Needs::Medallions) ? Value::shuffle_ganon_bosskey_medallions : is(key, O::Needs::Rewards) ? Value::shuffle_ganon_bosskey_dungeons :
            is(key, O::Needs::Tokens) ? Value::shuffle_ganon_bosskey_tokens : is(key, O::Needs::Hearts) ? Value::shuffle_ganon_bosskey_hearts :
            is(key, O::Needs::Triforces) ? Value::shuffle_ganon_bosskey_triforce : Value::shuffle_ganon_bosskey_vanilla;
        if (is(key, O::Needs::Stones)) world.Settings[ganon_bosskey_stones] = key.Count;
        if (is(key, O::Needs::Medallions)) world.Settings[ganon_bosskey_medallions] = key.Count;
        if (is(key, O::Needs::Rewards)) world.Settings[ganon_bosskey_rewards] = key.Count;
        if (is(key, O::Needs::Tokens)) world.Settings[ganon_bosskey_tokens] = key.Count;
        if (is(key, O::Needs::Hearts)) world.Settings[ganon_bosskey_hearts] = key.Count;
        if (is(key, O::Needs::Triforces)) world.Settings[triforce_goal_per_world] = key.Count;
    }
    // The Water Temple has no shortcut which its rules could use.
    constexpr uint16_t shortcuts[] = {shortcuts_Deku_Tree, shortcuts_Dodongos_Cavern, shortcuts_Jabu_Jabus_Belly,
        shortcuts_Forest_Temple, shortcuts_Fire_Temple, SettingCount, shortcuts_Shadow_Temple, shortcuts_Spirit_Temple};
    static_assert(std::size(shortcuts) == std::size(O::ShortcutDungeons));
    const unsigned open = O::ShortcutMask(rules, seed, mq);
    for (unsigned i = 0; i < std::size(shortcuts); ++i)
        if (shortcuts[i] != SettingCount) world.Settings[shortcuts[i]] = (open >> i) & 1;
    // From its far end the temple's own keys are not enough. See ApplyOpening.
    world.Start[Item::Small_Key_Shadow_Temple] = uint16_t(O::ShadowKeys(open));
}

// What the layout's chosen starting items are worth. Random ones must already be
// resolved. The steps of an upgrade are listed apart, see BuildWorld.
struct Step { Starting::Field Field; uint16_t Item; std::array<const char*, 3> Places; };
constexpr Step Steps[] = {
    {Starting::Hook, Item::Progressive_Hookshot, {"Graveyard Dampe Race Hookshot Chest", nullptr, nullptr}},
    {Starting::Strength, Item::Progressive_Strength_Upgrade, {"GC Darunias Joy", "Spirit Temple Silver Gauntlets Chest", nullptr}},
    {Starting::Scale, Item::Progressive_Scale, {"ZD Diving Minigame", "LH Adult Fishing", nullptr}},
    {Starting::Wallet, Item::Progressive_Wallet, {"Kak 10 Gold Skulltula Reward", "Kak 30 Gold Skulltula Reward", nullptr}},
    {Starting::Ocarina, Item::Ocarina, {"LW Gift from Saria", "HF Ocarina of Time Item", nullptr}}
};
inline void Equip(World& world, const Layout& layout) {
    namespace S = Starting;
    const auto own = [&](uint16_t item, unsigned count) { world.Start[item] = uint16_t(world.Start[item] + count); };
    constexpr uint16_t starters[] = {
        Item::Minuet_of_Forest, Item::Bolero_of_Fire, Item::Serenade_of_Water, Item::Requiem_of_Spirit,
        Item::Nocturne_of_Shadow, Item::Prelude_of_Light, Item::Zeldas_Lullaby, Item::Eponas_Song, Item::Sarias_Song,
        Item::Suns_Song, Item::Song_of_Time, Item::Song_of_Storms,
        Item::Hylian_Shield, Item::Mirror_Shield, Item::Goron_Tunic, Item::Zora_Tunic, Item::Hover_Boots, Item::None,
        Item::Fire_Arrows, Item::Dins_Fire, Item::Ice_Arrows, Item::Farores_Wind, Item::Light_Arrows, Item::Nayrus_Love
    };
    for (unsigned i = 0; i < std::size(starters); ++i)
        if ((layout.Starter & (1U << i)) && starters[i]) own(starters[i], 1);
    const auto level = [&](S::Field field) { return field.Get(layout.Extras); };
    own(Item::Kokiri_Sword, level(S::Sword));
    own(Item::Iron_Boots, level(S::Boots));
    own(Item::Magic_Meter, level(S::Magic));
    own(Item::Bomb_Bag, level(S::Bombs));
    own(Item::Bow, level(S::Bow));
    own(Item::Slingshot, level(S::Sling));
    own(Item::Boomerang, level(S::Boom));
    own(Item::Lens_of_Truth, level(S::Lens));
    own(Item::Megaton_Hammer, level(S::Hammer));
    own(Item::Bombchus_20, level(S::Chus));
    own(Item::Magic_Bean, 10 * level(S::Beans));
    own(Item::Piece_of_Heart, 4 * level(S::Hearts));
    if (level(S::TwoHanded) == 2) own(Item::Biggoron_Sword, 1);
    for (const auto& step : Steps) own(step.Item, level(step.Field));
}

// The rest of a layout's choices: houses, damage and settings
inline void ApplyRules(World& world, const Layout& layout, uint32_t seed) {
    const auto plan = PlanHouses(seed, layout.Pool);
    for (unsigned i = 0; i < std::size(Houses); ++i) {
        const auto& room = Houses[plan.Inside[i]];
        world.Leads[world.Exit(Houses[i].Outside, Houses[i].Inside)] = uint16_t(world.Region(room.Inside));
        world.Leads[world.Exit(room.Inside, room.Outside)] = uint16_t(world.Region(Houses[i].Outside));
    }
    constexpr uint16_t damage[] = {Value::damage_multiplier_half, Value::damage_multiplier_normal, Value::damage_multiplier_double,
                                   Value::damage_multiplier_quadruple, Value::damage_multiplier_ohko};
    world.Settings[damage_multiplier] = damage[Starting::DamageIndex(layout.Extras)];
    ApplySettings(world, layout.Rules, seed);
}

// An adult start counts as the child's: nothing found before the return is relied on.
inline World BuildWorld(const Layout& layout, uint32_t seed, const Rewards& items) {
    World world(layout.Mq);
    const auto& map = *world.Rules;
    for (unsigned i = 0; i < layout.Size(); ++i) {
        const auto* entry = FindLocation(layout.Mq, layout[i]);
        const unsigned place = entry ? world.Check(entry->Id()) : MaxPlaces;
        if (place < MaxPlaces) world.Holds[place] = GrantedAtStart(layout.Extras, items[i]) ? uint16_t(Item::None) : ItemOf(items[i]);
    }
    Equip(world, layout);
    // These places give one fixed step of an upgrade, not whichever comes next.
    // A step which Link already has adds nothing when he finds it again.
    for (const auto& step : Steps) {
        const unsigned have = step.Field.Get(layout.Extras);
        for (unsigned i = 0; i < map.PlaceCount; ++i) {
            if (map.Places[i].Holds != step.Item) continue;
            unsigned tier = 0;
            while (tier < step.Places.size() && step.Places[tier] && std::strcmp(world.Name(i), step.Places[tier])) ++tier;
            // Any other place is the last step. The quests name those chests differently.
            if (tier < have) world.Holds[i] = Item::None;
        }
    }
    ApplyRules(world, layout, seed);
    return world;
}

// The seed can be finished and every check in its pools can be collected.
inline bool Complete(const Layout& layout, const World& world, const Search& found) {
    if (!found.Won()) return false;
    // All Goals asks for every goal's items. They are what it takes to win here.
    if (layout.Rules[Randomizer::Settings::Reachable] != Randomizer::Settings::ReachAll) return true;
    for (unsigned i = 0; i < layout.Size(); ++i) {
        const auto* entry = FindLocation(layout.Mq, layout[i]);
        const unsigned place = entry ? world.Check(entry->Id()) : MaxPlaces;
        if (place == MaxPlaces || !found.Has(place)) return false;
    }
    return true;
}

inline bool Proves(const Layout& layout, uint32_t seed, const Rewards& items) {
    const auto world = BuildWorld(layout, seed, items);
    // With every locked door open first. That refuses most bad seeds at once.
    return Complete(layout, world, Search(world, ~0U)) && Complete(layout, world, Solve(world));
}

// For new games. Files which already exist only need Generate, so none is lost
// when the rules here grow stricter.
inline bool Validate(Layout layout, uint32_t seed, Rewards& items) {
    // The milestone search only knows the unmodified world.
    return (layout.Rules.Empty() ? Progression::Validate(layout, seed, items) : Generate(layout, seed, items)) &&
           ResolveStarting(layout, seed) && Proves(layout, seed, items);
}

// The first seed from here on which these rules accept, or 0.
inline uint32_t NextSeed(const Layout& layout, uint32_t seed) {
    Rewards items{};
    for (unsigned i = 0; i < 64; ++i, seed = seed % MaxSeed + 1)
        if (Validate(layout, seed, items)) return seed;
    return 0;
}

} // namespace Oot3dA32Window::Randomizer::Logic
