// The reference's settings beyond the original rule words, by its own names. Each
// keeps one fixed place in a game's record. Only ever add to the end of the list:
// a stored value's meaning depends on its place.
#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

namespace Oot3dA32Window::Randomizer::Settings {

// Native is the unmodified game's choice and is stored as zero. Default is the
// reference's, which a new game starts with. A list has one bit for each entry.
// Where only the full item pool gives a setting a meaning, both are the reference's.
enum class Kind : uint8_t { Choice, Number, List };
struct Row {
    const char *Id, *Label;
    const char* const* Choices;
    uint16_t Count, Native, Default;
    Kind What;
    // The first value of a number, and how far each is from the last
    uint16_t Least = 0, Step = 1;
    constexpr bool List() const { return What == Kind::List; }
    constexpr unsigned Width() const {
        if (List()) return Count;
        unsigned bits = 1;
        while ((1U << bits) < Count) ++bits;
        return bits;
    }
};
template<std::size_t N>
constexpr Row Pick(const char* id, const char* label, const char* const (&choices)[N], unsigned native, unsigned def) {
    return {id, label, choices, uint16_t(N), uint16_t(native), uint16_t(def), Kind::Choice};
}
template<std::size_t N>
constexpr Row List(const char* id, const char* label, const char* const (&entries)[N], unsigned chosen = 0) {
    // Which entries are on without a stored bit. Only the first 16 can be.
    return {id, label, entries, uint16_t(N), uint16_t(chosen), uint16_t(chosen), Kind::List};
}
// The choice of a number is its distance from the least
constexpr Row Number(const char* id, const char* label, unsigned least, unsigned most, unsigned native, unsigned def, unsigned step = 1) {
    return {id, label, nullptr, uint16_t((most - least) / step + 1), uint16_t((native - least) / step), uint16_t((def - least) / step),
            Kind::Number, uint16_t(least), uint16_t(step)};
}
constexpr const char* SwitchChoices[] = {"Off", "On"};
constexpr const char* StoneChoices[] = {"No Hints", "Hints; Need Mask of Truth", "Hints; Need Stone of Agony", "Hints; Need Nothing"};
constexpr const char* RauruChoices[] = {"No", "Yes", "Yes (Forced)"};
constexpr const char* ScarecrowChoices[] = {"Vanilla", "Fast", "Free"};
// The reference also changes the chests' pictures; the game has none for that.
constexpr const char* ChestChoices[] = {"Off", "Classic"};
constexpr const char* SpreadChoices[] = {"Balanced", "Strong", "Tournament", "Useless", "Very Strong"};
constexpr const char* OtherHintNames[] = {"Temple of Time Altar", "Dampé's Diary (Hookshot)", "Ganondorf (Light Arrows)", "Warp Songs and Owls",
    "House of Skulltula: 10", "House of Skulltula: 20", "House of Skulltula: 30", "House of Skulltula: 40", "House of Skulltula: 50",
    "House of Skulltula: 100", "Frogs Ocarina Game", "Unique Merchants", "Market Big Poes", "Deku Theater Skull Mask",
    "Deku Theater Mask of Truth"};
constexpr const char* GuideHintNames[] = {"Map gives dungeon location", "Compass gives boss location", "Compass gives reward info"};
constexpr Row Switch(const char* id, const char* label, bool native = false, bool def = false) {
    return Pick(id, label, SwitchChoices, native, def);
}

constexpr const char* ForestChoices[] = {"Open Forest", "Closed Deku", "Closed Forest"};
constexpr const char* GateChoices[] = {"Open Gate", "Zelda's Letter Opens Gate", "Closed Gate"};
constexpr const char* DoorChoices[] = {"Open", "Song of Time", "Ocarina of Time + Song of Time", "3 Spiritual Stones",
                                       "3 Stones + Song of Time", "3 Stones + OoT + SoT"};
constexpr const char* FountainChoices[] = {"Default Behavior (Closed)", "Open For Adult", "Always Open"};
constexpr const char* FortressChoices[] = {"Default Behavior", "Rescue One Carpenter", "Open Gerudo's Fortress"};
constexpr const char* ShortcutChoices[] = {"Off", "Specific Dungeons", "All Dungeons", "Random Dungeons"};
constexpr const char* ShortcutDungeons[] = {"Deku Tree", "Dodongo's Cavern", "Jabu Jabu's Belly", "Forest Temple",
                                            "Fire Temple", "Water Temple", "Shadow Temple", "Spirit Temple"};
constexpr const char* ReachableChoices[] = {"All", "All Goals", "Required Only"};
constexpr const char* GenerationChoices[] = {"Early Chests", "Full Item Pool"};
constexpr const char* SongChoices[] = {"Song Locations", "Dungeon Rewards", "Anywhere"};
constexpr const char* TokenChoices[] = {"Off", "Dungeons Only", "Overworld Only", "All Tokens"};
constexpr const char* ChildTradeItems[] = {"Weird Egg", "Chicken", "Zelda's Letter", "Keaton Mask", "Skull Mask", "Spooky Mask",
                                           "Bunny Hood", "Goron Mask", "Zora Mask", "Gerudo Mask", "Mask of Truth"};
constexpr const char* AdultTradeItems[] = {"Pocket Egg", "Pocket Cucco", "Cojiro", "Odd Mushroom", "Odd Potion", "Poacher's Saw",
                                           "Broken Sword", "Prescription", "Eyeball Frog", "Eyedrops", "Claim Check"};
constexpr const char* RewardChoices[] = {"Vanilla Locations", "Dungeon Reward Locations", "Own Dungeon", "Regional",
                                         "Overworld Only", "Any Dungeon", "Anywhere"};
constexpr const char* GuideChoices[] = {"Remove", "Start With", "Vanilla Locations", "Own Dungeon", "Regional",
                                        "Overworld Only", "Any Dungeon", "Anywhere"};
constexpr const char* KeyChoices[] = {"Remove (Keysy)", "Vanilla Locations", "Own Dungeon", "Regional", "Overworld Only",
                                      "Any Dungeon", "Anywhere (Keysanity)"};
constexpr const char* GanonChoices[] = {"Remove (Keysy)", "Vanilla Location", "Own Dungeon", "Regional", "Overworld Only",
                                        "Any Dungeon", "Anywhere (Keysanity)", "Light Arrow Cutscene", "Stones", "Medallions",
                                        "Dungeon Rewards", "Tokens", "Hearts"};
constexpr const char* BridgeChoices[] = {"Always Open", "Vanilla Requirements", "Spiritual Stones", "Medallions",
                                         "Dungeon Rewards", "Gold Skulltula Tokens", "Hearts", "Random"};
constexpr const char* EmptyChoices[] = {"Off", "Specific Dungeons", "Specific Rewards", "Count"};
constexpr const char* RewardItems[] = {"Kokiri Emerald", "Goron Ruby", "Zora Sapphire", "Light Medallion", "Forest Medallion",
                                       "Fire Medallion", "Water Medallion", "Shadow Medallion", "Spirit Medallion"};
constexpr const char* HideoutChoices[] = {"Vanilla Locations", "Gerudo Fortress Region", "Regional", "Overworld Only",
                                          "Any Dungeon", "Anywhere (Keysanity)"};
constexpr const char* RingChoices[] = {"Off", "Choose Dungeons", "All Dungeons", "Random Selection"};
constexpr const char* RingPlaces[] = {"Thieves' Hideout", "Treasure Chest Game", "Forest Temple", "Fire Temple", "Water Temple",
                                      "Shadow Temple", "Spirit Temple", "Bottom of the Well", "Gerudo Training Ground",
                                      "Ganon's Castle"};
constexpr const char* PoolChoices[] = {"Ludicrous", "Plentiful", "Balanced", "Scarce", "Minimal"};
constexpr const char* InteriorChoices[] = {"Off", "Simple Interiors", "All Interiors"};
constexpr const char* FortressHeartChoices[] = {"Remove", "Vanilla", "Shuffle"};
constexpr const char* DungeonDoorChoices[] = {"Off", "Dungeon", "Dungeon and Ganon"};
constexpr const char* BossDoorChoices[] = {"Off", "Age-Restricted", "Full"};
constexpr const char* SpawnChoices[] = {"Child", "Adult"};
constexpr const char* ThingChoices[] = {"Off", "All", "Overworld Only", "Dungeons Only"};
constexpr const char* ScrubChoices[] = {"Off", "On (Affordable)", "On (Expensive)", "On (Random Prices)"};
constexpr const char* LoachChoices[] = {"Off", "Vanilla Behavior", "Easier Behavior"};
constexpr const char* ShopChoices[] = {"Off", "0 Items Per Shop", "1 Item Per Shop", "2 Items Per Shop", "3 Items Per Shop",
                                       "4 Items Per Shop", "Random # of Items Per Shop"};
constexpr const char* PriceChoices[] = {"Vanilla", "Weighted", "Uniform"};
constexpr const char* GameKeyChoices[] = {"Remove (Keysy)", "Vanilla Locations", "Regional", "Overworld Only", "Any Dungeon",
                                          "Anywhere (Keysanity)"};
constexpr const char* SilverChoices[] = {"Remove", "Vanilla Locations", "Own Dungeon", "Regional", "Overworld Only", "Any Dungeon",
                                         "Anywhere"};
constexpr const char* PouchChoices[] = {"Off", "Choose Puzzles", "All Puzzles", "Random Puzzles"};
constexpr const char* SilverPuzzles[] = {
    "Dodongo's Cavern Staircase", "Ice Cavern Spinning Scythe", "Ice Cavern Push Block", "Bottom of the Well Basement",
    "Shadow Temple Scythe Shortcut", "Shadow Temple Invisible Blades", "Shadow Temple Huge Pit", "Shadow Temple Invisible Spikes",
    "Gerudo Training Ground Slopes", "Gerudo Training Ground Lava", "Gerudo Training Ground Water", "Spirit Temple Child Early Torches",
    "Spirit Temple Adult Boulders", "Spirit Temple Lobby and Lower Adult", "Spirit Temple Sun Block", "Spirit Temple Adult Climb",
    "Ganon's Castle Spirit Trial", "Ganon's Castle Light Trial", "Ganon's Castle Fire Trial", "Ganon's Castle Shadow Trial",
    "Ganon's Castle Water Trial", "Ganon's Castle Forest Trial"
};
constexpr const char* TrapChoices[] = {"No Ice Traps", "Normal Ice Traps", "Extra Ice Traps", "Ice Trap Mayhem",
                                       "Ice Trap Onslaught", "Custom (count)", "Custom (%)"};
constexpr const char* TextChoices[] = {"No Text Shuffled", "Shuffled except Important Text", "All Text Shuffled"};
constexpr const char* BonkChoices[] = {"No Damage", "Quarter Heart", "Half Heart", "Whole Heart", "Two Hearts", "One Bonk KO"};
constexpr const char* MelodyNames[] = {"Top Row Songs", "Warp Songs", "Frogs Ocarina Game"};
constexpr const char* TrapLookChoices[] = {"Major Items Only", "Junk Items Only", "Anything"};
constexpr const char* MinorNames[] = {"Bombchus", "Deku & Hylian Shields", "Deku Stick & Nut Capacity"};

enum Field : unsigned {
    OpenForest, KakarikoGate, DoorOfTime, ZoraFountain, GerudoFortress, ShortcutMode, Shortcuts, Reachable,
    // Which generator made the game. Never shown. Change nothing about what an
    // existing one makes of a seed, and add a choice for a new one.
    Generation,
    ShuffleSongs, Tokensanity, KokiriSword, Ocarinas, GerudoCard, Beans, Merchants, FrogRupees, HundredTokens,
    ChildTrades, AdultTradeShuffle, AdultTrades, ShuffleRewards,
    Maps, Compasses, SmallKeys, HideoutKeys, BossKeys, GanonKey, RingMode, Rings, RingBossKey,
    ItemPool, IceTraps, OneMajor,
    Interiors, HideoutDoors, FortressHeart, Grottos, DungeonDoors, BossDoors, TowerDoor, OverworldDoors, RiverExit, OwlDrops,
    WarpSongs, Spawns,
    Bridge, BridgeMedallions, BridgeStones, BridgeRewards, BridgeTokens, BridgeHearts, TrialsRandom, Trials,
    EmptyMode, EmptyDungeons, EmptyRewards, EmptyCount, TriforceHunt, TriforceCount, TriforceGoal,
    GanonMedallions, GanonStones, GanonRewards, GanonTokens, GanonHearts,
    FreeBombchus, LooseItems, Pots, EmptyPots, Crates, EmptyCrates, Cows, Hives, Wonders, Scrubs, Loach,
    GameKeys, SilverRupees, PouchMode, Pouches,
    Shops, Prices, LeastPrice, MostPrice, Notes,
    RandomRules, NightTokens, ClearHints, StoneHints, HintSpread, OtherHints, GuideHints,
    RauruGift, SkipTower, SkipStealth, SkipRace, ShortGames, MaskQuest, FastChests, Scarecrow, FastHood, KeepMasks, PlantBeans,
    RutoReady, FastBoat, RandomCuccos, Cuccos, RandomPoes, Poes, ChestLooks, HiddenChests, BlueArrows,
    MinorChests, LensGame, TrapPercent, TrapCount, TrapLook, Melodies, Texts, Bonks,
    FieldCount
};
// The fields which only the full item pool reads
constexpr Field FirstPoolField = ShuffleSongs, LastPoolField = Field(FieldCount - 1);
constexpr Row Rows[] = {
    Pick("open_forest", "Forest", ForestChoices, 2, 2),
    Pick("open_kakariko", "Kakariko Gate", GateChoices, 2, 2),
    Pick("open_door_of_time", "Door of Time", DoorChoices, 5, 1),
    Pick("zora_fountain", "Zora's Fountain", FountainChoices, 0, 0),
    Pick("gerudo_fortress", "Gerudo's Fortress", FortressChoices, 0, 0),
    Pick("dungeon_shortcuts_choice", "Dungeon Boss Shortcuts Mode", ShortcutChoices, 0, 0),
    List("dungeon_shortcuts", "Dungeon Boss Shortcuts", ShortcutDungeons),
    Pick("reachable_locations", "Guarantee Reachable Locations", ReachableChoices, 0, 0),
    Pick("generation", "Item Shuffle", GenerationChoices, 0, 1),
    Pick("shuffle_song_items", "Shuffle Songs", SongChoices, 0, 0),
    Pick("tokensanity", "Tokensanity", TokenChoices, 0, 0),
    Switch("shuffle_kokiri_sword", "Shuffle Kokiri Sword", true, true),
    Switch("shuffle_ocarinas", "Shuffle Ocarinas"),
    Switch("shuffle_gerudo_card", "Shuffle Gerudo Card"),
    Switch("shuffle_beans", "Shuffle Magic Beans"),
    Switch("shuffle_expensive_merchants", "Shuffle Expensive Merchants"),
    Switch("shuffle_frog_song_rupees", "Shuffle Frog Song Rupees"),
    Switch("shuffle_100_skulltula_rupee", "Shuffle 100 Skulltula Reward"),
    List("shuffle_child_trade", "Shuffle Child Trade Sequence Items", ChildTradeItems),
    Switch("adult_trade_shuffle", "Shuffle All Selected Adult Trade Items"),
    List("adult_trade_start", "Shuffle Adult Trade Sequence Items", AdultTradeItems, 0x7ff),
    Pick("shuffle_dungeon_rewards", "Shuffle Dungeon Rewards", RewardChoices, 1, 1),
    Pick("shuffle_map", "Maps", GuideChoices, 3, 3),
    Pick("shuffle_compass", "Compasses", GuideChoices, 3, 3),
    Pick("shuffle_smallkeys", "Small Keys", KeyChoices, 2, 2),
    Pick("shuffle_hideoutkeys", "Thieves' Hideout Keys", HideoutChoices, 0, 0),
    Pick("shuffle_bosskeys", "Boss Keys", KeyChoices, 2, 2),
    Pick("shuffle_ganon_bosskey", "Ganon's Boss Key", GanonChoices, 2, 2),
    Pick("key_rings_choice", "Key Rings Mode", RingChoices, 0, 0),
    List("key_rings", "Key Rings", RingPlaces),
    Switch("keyring_give_bk", "Key Rings give Boss Keys"),
    Pick("item_pool_value", "Item Pool", PoolChoices, 2, 2),
    Pick("junk_ice_traps", "Ice Traps", TrapChoices, 1, 1),
    Switch("one_item_per_dungeon", "Dungeons Have One Major Item"),
    Pick("shuffle_interior_entrances", "Shuffle Interior Entrances", InteriorChoices, 0, 0),
    Switch("shuffle_hideout_entrances", "Shuffle Thieves' Hideout Entrances"),
    Pick("shuffle_gerudo_fortress_heart_piece", "Shuffle Gerudo Fortress Heart Piece", FortressHeartChoices, 1, 0),
    Switch("shuffle_grotto_entrances", "Shuffle Grotto Entrances"),
    Pick("shuffle_dungeon_entrances", "Shuffle Dungeon Entrances", DungeonDoorChoices, 0, 0),
    Pick("shuffle_bosses", "Shuffle Boss Entrances", BossDoorChoices, 0, 0),
    Switch("shuffle_ganon_tower", "Shuffle Ganon's Tower Entrance"),
    Switch("shuffle_overworld_entrances", "Shuffle Overworld Entrances"),
    Switch("shuffle_gerudo_valley_river_exit", "Shuffle Gerudo Valley River Exit"),
    Switch("owl_drops", "Randomize Owl Drops"),
    Switch("warp_songs", "Randomize Warp Song Destinations"),
    List("spawn_positions", "Randomize Overworld Spawns", SpawnChoices),
    Pick("bridge", "Rainbow Bridge Requirement", BridgeChoices, 1, 3),
    Number("bridge_medallions", "Medallions Required for Bridge", 1, 6, 6, 6),
    Number("bridge_stones", "Spiritual Stones Required for Bridge", 1, 3, 3, 3),
    Number("bridge_rewards", "Dungeon Rewards Required for Bridge", 1, 9, 9, 9),
    Number("bridge_tokens", "Skulltulas Required for Bridge", 1, 100, 100, 100),
    Number("bridge_hearts", "Hearts Required for Bridge", 4, 20, 20, 20),
    Switch("trials_random", "Random Number of Ganon's Trials"),
    Number("trials", "Ganon's Trials Count", 0, 6, 6, 6),
    Pick("empty_dungeons_mode", "Pre-completed Dungeons Mode", EmptyChoices, 0, 0),
    List("empty_dungeons_specific", "Pre-completed Dungeons", ShortcutDungeons),
    List("empty_dungeons_rewards", "Pre-completed Dungeon Rewards", RewardItems),
    Number("empty_dungeons_count", "Pre-completed Dungeon Count", 1, 8, 2, 2),
    Switch("triforce_hunt", "Triforce Hunt"),
    Number("triforce_count_per_world", "Triforces Per World", 1, 200, 30, 30),
    Number("triforce_goal_per_world", "Required Triforces Per World", 1, 100, 20, 20),
    Number("ganon_bosskey_medallions", "Medallions Required for Ganon's BK", 1, 6, 6, 6),
    Number("ganon_bosskey_stones", "Spiritual Stones Required for Ganon's BK", 1, 3, 3, 3),
    Number("ganon_bosskey_rewards", "Dungeon Rewards Required for Ganon's BK", 1, 9, 9, 9),
    Number("ganon_bosskey_tokens", "Gold Skulltula Tokens Required for Ganon's BK", 1, 100, 100, 100),
    Number("ganon_bosskey_hearts", "Hearts Required for Ganon's BK", 4, 20, 20, 20),
    Switch("free_bombchu_drops", "Add Bombchu Bag and Drops", false, true),
    Pick("shuffle_freestanding_items", "Shuffle Rupees & Hearts", ThingChoices, 0, 0),
    Pick("shuffle_pots", "Shuffle Pots", ThingChoices, 0, 0),
    Switch("shuffle_empty_pots", "Include Empty Pots"),
    Pick("shuffle_crates", "Shuffle Crates", ThingChoices, 0, 0),
    Switch("shuffle_empty_crates", "Include Empty Crates"),
    Switch("shuffle_cows", "Shuffle Cows"),
    Switch("shuffle_beehives", "Shuffle Beehives"),
    Switch("shuffle_wonderitems", "Shuffle Wonderitems"),
    Pick("shuffle_scrubs", "Scrub Shuffle", ScrubChoices, 0, 0),
    Pick("shuffle_loach_reward", "Shuffle Hyrule Loach Reward", LoachChoices, 0, 0),
    Pick("shuffle_tcgkeys", "Treasure Chest Game Keys", GameKeyChoices, 1, 1),
    Pick("shuffle_silver_rupees", "Shuffle Silver Rupees", SilverChoices, 1, 1),
    Pick("silver_rupee_pouches_choice", "Silver Rupee Pouches Mode", PouchChoices, 0, 0),
    List("silver_rupee_pouches", "Silver Rupee Pouches", SilverPuzzles),
    Pick("shopsanity", "Shopsanity", ShopChoices, 0, 0),
    Pick("special_deal_price_distribution", "Special Deal Prices", PriceChoices, 1, 1),
    Number("special_deal_price_min", "Minimum Special Deal Price", 0, 995, 0, 0, 5),
    Number("special_deal_price_max", "Maximum Special Deal Price", 0, 995, 300, 300, 5),
    Switch("shuffle_individual_ocarina_notes", "Shuffle Individual Ocarina Notes"),
    Switch("randomize_settings", "Randomize Main Rule Settings"),
    Switch("logic_no_night_tokens_without_suns_song", "Nighttime Skulltulas Expect Sun's Song"),
    Switch("clearer_hints", "Clearer Hints", true, true),
    Pick("hints", "Gossip Stones", StoneChoices, 3, 3),
    Pick("hint_dist", "Hint Distribution", SpreadChoices, 0, 0),
    List("misc_hints", "Misc. Hints", OtherHintNames, 0x0d),
    List("enhance_map_compass", "Maps and Compasses Give Information", GuideHintNames),
    Pick("skip_reward_from_rauru", "Free Reward from Rauru", RauruChoices, 0, 0),
    Switch("no_escape_sequence", "Skip Tower Escape Sequence"),
    Switch("no_guard_stealth", "Skip Child Stealth"),
    Switch("no_epona_race", "Skip Epona Race"),
    Switch("skip_some_minigame_phases", "Skip Some Minigame Phases"),
    Switch("complete_mask_quest", "Complete Mask Quest"),
    Switch("fast_chests", "Fast Chest Cutscenes", false, true),
    Pick("scarecrow_behavior", "Scarecrow Behavior", ScarecrowChoices, 0, 0),
    Switch("fast_bunny_hood", "Fast Bunny Hood"),
    Switch("auto_equip_masks", "Maintain Mask Equips through Scene Changes"),
    Switch("plant_beans", "Plant Magic Beans"),
    Switch("ruto_already_f1_jabu", "Ruto Already at F1"),
    Switch("fast_shadow_boat", "Fast Shadow Boat"),
    Switch("chicken_count_random", "Random Cucco Count"),
    Number("chicken_count", "Cucco Count", 0, 7, 7, 7),
    Switch("big_poe_count_random", "Random Big Poe Target Count"),
    Number("big_poe_count", "Big Poe Target Count", 1, 10, 10, 10),
    Pick("correct_chest_appearances", "Chest Appearance Matches Contents", ChestChoices, 0, 0),
    Switch("invisible_chests", "Invisible Chests"),
    Switch("blue_fire_arrows", "Blue Fire Arrows"),
    List("minor_items_as_major_chest", "Minor Items in Big/Gold chests", MinorNames),
    Switch("tcg_requires_lens", "Require Lens of Truth for Treasure Chest Game"),
    Number("custom_ice_trap_percent", "Custom Ice Trap Percent", 0, 100, 50, 50),
    Number("custom_ice_trap_count", "Custom Ice Trap Count", 0, 2000, 100, 100),
    Pick("ice_trap_appearance", "Ice Trap Appearance", TrapLookChoices, 0, 0),
    List("ocarina_songs", "Randomize Ocarina Melodies", MelodyNames),
    Pick("text_shuffle", "Text Shuffle", TextChoices, 0, 0),
    Pick("deadly_bonks", "Bonks Do Damage", BonkChoices, 0, 0),
};
static_assert(std::size(Rows) == FieldCount);

// The choices of some settings, by name
enum Forest : unsigned { ForestOpen, ForestClosedDeku, ForestClosed };
enum Gate : unsigned { GateOpen, GateLetter, GateClosed };
enum Door : unsigned { DoorOpen, DoorSong, DoorOcarinaSong, DoorStones, DoorStonesSong, DoorNative };
enum Fountain : unsigned { FountainClosed, FountainAdult, FountainOpen };
enum Fortress : unsigned { FortressNative, FortressFast, FortressOpen };
enum ShortcutsMode : unsigned { ShortcutsOff, ShortcutsChosen, ShortcutsAll, ShortcutsRandom };
enum Guarantee : unsigned { ReachAll, ReachGoals, ReachRequired };
enum Generations : unsigned { EarlyChests, FullPool };
enum HeartAtFortress : unsigned { HeartRemoved, HeartInPlace, HeartShuffled };
enum BridgeNeeds : unsigned { BridgeOpen, BridgeNative, BridgeByStones, BridgeByMedallions, BridgeByRewards, BridgeByTokens,
                              BridgeByHearts, BridgeRandom };
enum GanonKeys : unsigned { GanonAnywhere = 6, GanonScene, GanonByStones, GanonByMedallions, GanonByRewards, GanonByTokens,
                            GanonByHearts };
enum EmptyModes : unsigned { EmptyOff, EmptyChosen, EmptyByReward, EmptyByCount };
enum StoneHintKinds : unsigned { StonesSilent, StonesMask, StonesAgony, StonesAlways };
enum Spreading : unsigned { SpreadBalanced, SpreadStrong, SpreadTournament, SpreadUseless, SpreadVeryStrong };
enum OtherHintKinds : unsigned { HintAltar, HintDiary, HintGanondorf, HintWarps, HintTokens, HintFrogs = 10, HintMerchants, HintPoes, HintSkull, HintTruth };
enum GuideKinds : unsigned { MapPlace, CompassBoss, CompassReward };
enum RauruGifts : unsigned { RauruWaits, RauruGives, RauruForced };
enum ScarecrowKinds : unsigned { ScarecrowNative, ScarecrowFast, ScarecrowFree };
enum KeysOfTheGame : unsigned { GameKeysRemoved, GameKeysInPlace };
enum Silvers : unsigned { SilverRemoved, SilverInPlace };
enum PouchModes : unsigned { PouchesOff, PouchesChosen, PouchesAll, PouchesRandom };
enum ShopModes : unsigned { ShopsOff, ShopsMixed, ShopsRandom = 6 };
enum PriceKinds : unsigned { PricesNative, PricesWeighted, PricesUniform };
enum TrapKinds : unsigned { TrapsByCount = 5, TrapsByPercent };
enum TextKinds : unsigned { TextsPlain, TextsButImportant, TextsAll };
enum BonkKinds : unsigned { BonksHarmless, BonksQuarter, BonksHalf, BonksWhole, BonksTwo, BonksFatal };
enum TrapLooks : unsigned { TrapsMajor, TrapsJunk, TrapsAny };
enum RingsMode : unsigned { RingsOff, RingsChosen, RingsAll, RingsRandom };

constexpr unsigned MaxBits = 1024;
constexpr auto Places = [] {
    std::array<uint16_t, FieldCount + 1> at{};
    for (unsigned i = 0; i < FieldCount; ++i) at[i + 1] = uint16_t(at[i] + Rows[i].Width());
    return at;
}();
constexpr unsigned UsedBits = Places[FieldCount];
static_assert(UsedBits <= MaxBits);

// One game's choices. The empty set is the unmodified game, as in every record
// and code written before these settings existed.
struct Values {
    std::array<uint32_t, MaxBits / 32> Words{};

    constexpr unsigned Bits(unsigned at, unsigned width) const {
        unsigned value = 0;
        for (unsigned i = 0; i < width && at + i < MaxBits; ++i)
            value |= ((Words[(at + i) / 32] >> ((at + i) % 32)) & 1U) << i;
        return value;
    }
    constexpr void Put(unsigned at, unsigned width, unsigned value) {
        for (unsigned i = 0; i < width && at + i < MaxBits; ++i) {
            const uint32_t bit = 1U << ((at + i) % 32);
            auto& word = Words[(at + i) / 32];
            word = (value >> i) & 1U ? word | bit : word & ~bit;
        }
    }
    constexpr unsigned operator[](Field field) const {
        const auto& row = Rows[field];
        return (Bits(Places[field], row.Width()) + row.Native) % row.Count;
    }
    constexpr Values& Set(Field field, unsigned choice) {
        const auto& row = Rows[field];
        Put(Places[field], row.Width(), (choice + row.Count - row.Native) % row.Count);
        return *this;
    }
    constexpr unsigned Amount(Field number) const { return (*this)[number] * Rows[number].Step + Rows[number].Least; }
    static constexpr unsigned Given(Field list, unsigned entry) { return entry < 16 ? (Rows[list].Native >> entry) & 1U : 0; }
    constexpr bool Has(Field list, unsigned entry) const { return Bits(Places[list] + entry, 1) != Given(list, entry); }
    constexpr Values& Switch(Field list, unsigned entry, bool on) {
        Put(Places[list] + entry, 1, unsigned(on) ^ Given(list, entry));
        return *this;
    }
    // A short list as bits
    constexpr unsigned Mask(Field list) const { return Bits(Places[list], Rows[list].Count) ^ Rows[list].Native; }
    constexpr bool Full() const { return (*this)[Generation] != 0; }
    constexpr unsigned Chosen(Field list) const {
        unsigned n = 0;
        for (unsigned i = 0; i < Rows[list].Count; ++i) n += Has(list, i);
        return n;
    }
    constexpr bool Empty() const {
        for (auto word : Words) if (word) return false;
        return true;
    }
    constexpr bool operator==(const Values&) const = default;
};

// Nothing which this build does not know, and nothing which a menu would hide.
// Without the item pool its settings are all the unmodified game's.
constexpr void ForgetPool(Values& v) {
    v.Set(Generation, EarlyChests);
    for (unsigned i = Places[FirstPoolField]; i < Places[LastPoolField + 1]; ++i) v.Put(i, 1, 0);
}
constexpr bool Valid(const Values& v) {
    for (unsigned i = UsedBits; i < MaxBits; ++i) if (v.Bits(i, 1)) return false;
    for (unsigned i = 0; i < FieldCount; ++i)
        if (!Rows[i].List() && v.Bits(Places[i], Rows[i].Width()) >= Rows[i].Count) return false;
    if (!v.Full())
        for (unsigned i = Places[FirstPoolField]; i < Places[LastPoolField + 1]; ++i) if (v.Bits(i, 1)) return false;
    return (v[ShortcutMode] == ShortcutsChosen || !v.Chosen(Shortcuts)) && (v[RingMode] == RingsChosen || !v.Chosen(Rings)) &&
           (v[RingMode] != RingsOff || !v[RingBossKey]) && (v.Chosen(AdultTrades) || !v[AdultTradeShuffle]) &&
           (v[EmptyMode] == EmptyChosen || !v.Chosen(EmptyDungeons)) && (v[EmptyMode] == EmptyByReward || !v.Chosen(EmptyRewards)) &&
           (v[Pots] || !v[EmptyPots]) && (v[Crates] || !v[EmptyCrates]) && (v[SilverRupees] > SilverInPlace || !v[PouchMode]) &&
           (v[PouchMode] == PouchesChosen || !v.Chosen(Pouches)) &&
           v.Amount(LeastPrice) <= v.Amount(MostPrice) &&
           (!v[TriforceHunt] || v.Amount(TriforceGoal) <= v.Amount(TriforceCount));
}

constexpr Values Defaults() {
    Values v;
    for (unsigned i = 0; i < FieldCount; ++i)
        if (!Rows[i].List()) v.Set(Field(i), Rows[i].Default);
    return v;
}
static_assert(Valid(Values{}) && Valid(Defaults()));

// Hexadecimal, lowest digit first and without the empty end.
inline std::string Text(const Values& v) {
    std::string text;
    for (unsigned i = 0; i < MaxBits; i += 4) text += "0123456789abcdef"[v.Bits(i, 4)];
    text.erase(text.find_last_not_of('0') + 1);
    return text;
}
inline bool Parse(std::string_view text, Values& v) {
    if (text.empty() || text.size() > MaxBits / 4 || text.back() == '0') return false;
    Values read;
    for (unsigned i = 0; i < text.size(); ++i) {
        const auto digit = std::string_view("0123456789abcdef").find(text[i]);
        if (digit == std::string_view::npos) return false;
        read.Put(4 * i, 4, unsigned(digit));
    }
    if (!Valid(read)) return false;
    v = read;
    return true;
}

// A set of the reference's locations, each by its place in the reference's own list
struct Marks {
    static constexpr unsigned Size = 2208;
    std::array<uint32_t, Size / 32> Words{};
    constexpr bool Has(unsigned i) const { return i < Size && ((Words[i / 32] >> (i % 32)) & 1U); }
    constexpr void Set(unsigned i, bool on = true) {
        if (i < Size) Words[i / 32] = on ? Words[i / 32] | 1U << (i % 32) : Words[i / 32] & ~(1U << (i % 32));
    }
    constexpr unsigned Count() const {
        unsigned n = 0;
        for (auto word : Words) n += unsigned(std::popcount(word));
        return n;
    }
    constexpr bool Empty() const { return !Count(); }
    constexpr bool operator==(const Marks&) const = default;
};
// Four hexadecimal digits for each number, or a dash for none
inline std::string Hex4(unsigned value) {
    std::string text(4, '0');
    for (unsigned i = 4; i--; value >>= 4) text[i] = "0123456789abcdef"[value & 15];
    return text;
}
inline bool Hex4(std::string_view text, unsigned at, unsigned& value) {
    if (at + 4 > text.size()) return false;
    value = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const auto digit = std::string_view("0123456789abcdef").find(text[at + i]);
        if (digit == std::string_view::npos) return false;
        value = value << 4 | unsigned(digit);
    }
    return true;
}
inline std::string Text(const Marks& marks) {
    std::string text;
    for (unsigned i = 0; i < Marks::Size; ++i) if (marks.Has(i)) text += Hex4(i);
    return text.empty() ? "-" : text;
}
inline bool Parse(std::string_view text, Marks& marks) {
    marks = {};
    if (text == "-") return true;
    if (text.empty() || text.size() % 4) return false;
    for (unsigned at = 0, last = 0; at < text.size(); at += 4) {
        unsigned value;
        if (!Hex4(text, at, value) || value >= Marks::Size || (at && value <= last)) return false;
        marks.Set(last = value);
    }
    return true;
}

// The choice as the menus and the report show it
inline std::string Shown(const Values& v, Field field) {
    const auto& row = Rows[field];
    if (row.What == Kind::Number) return std::to_string(v.Amount(field));
    if (row.What == Kind::Choice) return row.Choices[v[field]];
    const unsigned n = v.Chosen(field);
    return n ? std::to_string(n) + " selected" : "None selected";
}

// The dungeons with an open way to their boss, as bits of ShortcutDungeons.
// Closed Forest asks for the Deku Tree first, so it gives way to a start or a way which
// can be outside the forest.
constexpr unsigned ForestOf(const Values& v) {
    const bool apart = v.Full() && (v[Interiors] == 2 || v[HideoutDoors] || v[OverworldDoors] || v[WarpSongs] || v.Mask(Spawns));
    return apart && v[OpenForest] == ForestClosed ? unsigned(ForestClosedDeku) : v[OpenForest];
}
constexpr unsigned ShortcutMask(const Values& v, uint32_t seed, bool mq) {
    constexpr unsigned count = std::size(ShortcutDungeons), all = (1U << count) - 1;
    if (v[ShortcutMode] == ShortcutsAll) return all;
    if (v[ShortcutMode] == ShortcutsChosen) return v.Bits(Places[Shortcuts], count);
    if (v[ShortcutMode] != ShortcutsRandom) return 0;
    // A random number of dungeons and then which, as in the reference. Its own
    // stream, so it changes no item.
    uint32_t state = seed ^ (mq ? 0x6b0c91e5U : 0x35d81f27U);
    const auto roll = [&](unsigned n) {
        state = state * 1664525U + 1013904223U;
        return unsigned((uint64_t(state) * n) >> 32);
    };
    (void)roll(1);
    unsigned mask = 0, left = roll(count + 1);
    while (left) {
        const unsigned bit = 1U << roll(count);
        if (mask & bit) continue;
        mask |= bit;
        --left;
    }
    return mask;
}

// What a goal asks for
enum class Needs : uint8_t { Nothing, Native, Stones, Medallions, Rewards, Tokens, Hearts, Triforces, Scene, Item };
struct Goal {
    Needs What = Needs::Native;
    uint8_t Count = 0;
    constexpr bool operator==(const Goal&) const = default;
};
// Ganon's trials in the order of his castle's barriers in the rules
constexpr const char* TrialNames[] = {"Forest", "Fire", "Water", "Shadow", "Spirit", "Light"};
struct Goals {
    Goal Bridge, Key;
    // Bits of TrialNames which are left to do, and of ShortcutDungeons which are already
    // done. The latter can also depend on where the rewards are.
    uint8_t Trials = 0x3f, Empty = 0;
};
constexpr Goals GoalsOf(const Values& v, uint32_t seed) {
    Goals goals;
    if (!v.Full()) return goals;
    uint32_t state = seed ^ 0x2f6b3d19U;
    const auto roll = [&](unsigned n) {
        state = state * 1664525U + 1013904223U;
        return unsigned((uint64_t(state) * n) >> 32);
    };
    (void)roll(1);
    const auto some = [&](unsigned of, unsigned count) {
        unsigned mask = 0;
        while (count) {
            const unsigned bit = 1U << roll(of);
            if (mask & bit) continue;
            mask |= bit;
            --count;
        }
        return uint8_t(mask);
    };
    // Each draw is made, used or not, so that one setting does not change another's.
    constexpr unsigned any[] = {BridgeOpen, BridgeByMedallions, BridgeByRewards, BridgeByStones, BridgeNative};
    const unsigned bridge = any[roll(5)], trials = roll(7);
    const bool random = v[Bridge] == BridgeRandom;
    switch (random ? bridge : v[Bridge]) {
    case BridgeOpen: goals.Bridge = {Needs::Nothing, 0}; break;
    case BridgeByStones: goals.Bridge = {Needs::Stones, uint8_t(random ? 3 : v.Amount(BridgeStones))}; break;
    case BridgeByMedallions: goals.Bridge = {Needs::Medallions, uint8_t(random ? 6 : v.Amount(BridgeMedallions))}; break;
    case BridgeByRewards: goals.Bridge = {Needs::Rewards, uint8_t(random ? 9 : v.Amount(BridgeRewards))}; break;
    case BridgeByTokens: goals.Bridge = {Needs::Tokens, uint8_t(v.Amount(BridgeTokens))}; break;
    case BridgeByHearts: goals.Bridge = {Needs::Hearts, uint8_t(v.Amount(BridgeHearts))}; break;
    default: break;
    }
    goals.Trials = some(6, v[TrialsRandom] ? trials : v.Amount(Trials));
    state = seed ^ 0x71c8a50dU;
    (void)roll(1);
    if (v[EmptyMode] == EmptyChosen) goals.Empty = uint8_t(v.Mask(EmptyDungeons));
    else if (v[EmptyMode] == EmptyByCount) goals.Empty = some(8, v.Amount(EmptyCount));
    goals.Key = {Needs::Item, 0};
    switch (v[GanonKey]) {
    case GanonScene: goals.Key = {Needs::Scene, 0}; break;
    case GanonByStones: goals.Key = {Needs::Stones, uint8_t(v.Amount(GanonStones))}; break;
    case GanonByMedallions: goals.Key = {Needs::Medallions, uint8_t(v.Amount(GanonMedallions))}; break;
    case GanonByRewards: goals.Key = {Needs::Rewards, uint8_t(v.Amount(GanonRewards))}; break;
    case GanonByTokens: goals.Key = {Needs::Tokens, uint8_t(v.Amount(GanonTokens))}; break;
    case GanonByHearts: goals.Key = {Needs::Hearts, uint8_t(v.Amount(GanonHearts))}; break;
    default: break;
    }
    if (v[TriforceHunt]) goals.Key = {Needs::Triforces, uint8_t(v.Amount(TriforceGoal))};
    return goals;
}

// How many cuccos their keeper asks for, and how many Big Poes the collector pays for
struct Counts { uint8_t Cuccos = 7, Poes = 10; };
constexpr Counts CountsOf(const Values& v, uint32_t seed) {
    Counts counts;
    if (!v.Full()) return counts;
    uint32_t state = (seed ^ 0x4be19a27U) * 1664525U + 1013904223U;
    const unsigned cuccos = unsigned((uint64_t(state) * 8) >> 32);
    state = state * 1664525U + 1013904223U;
    const unsigned poes = 1 + unsigned((uint64_t(state) * 10) >> 32);
    counts.Cuccos = uint8_t(v[RandomCuccos] ? cuccos : v.Amount(Cuccos));
    counts.Poes = uint8_t(v[RandomPoes] ? poes : v.Amount(Poes));
    return counts;
}

// As the reference: with the Shadow Temple's shortcut Link starts with two of its
// keys, because he can come to its locked doors from either side.
constexpr unsigned ShadowKeys(unsigned shortcuts) { return shortcuts & (1U << 6) ? 2 : 0; }

} // namespace Oot3dA32Window::Randomizer::Settings
