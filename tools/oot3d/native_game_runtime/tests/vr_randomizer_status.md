# VR Randomizer beta, 19 December 2026

For the CE baseline, remaining implementation and verified test commands,
start with the [agent handoff](vr_randomizer_remaining.md) and
[searchable field inventory](vr_randomizer_coverage.html). Older sections
below record prior revisions and playtests.

The VR file menu offers Standard and Randomizer (Beta) when creating a
new file in Normal or Master Quest. Choose Randomizer, enter or roll a seed,
choose settings and validate. Use the pause menu for the tracker and hints.
For a repeatable game, use the same layout, seed and settings.

Keep randomized games on a compatible build. BK and builds compiled with
`TRIAEVUM_VR_RANDOMIZER=0` ignore seed records. They can award the original
items and consume shuffled checks. Keep the entire savedata directory together
when transferring saves. The beta writes a per-slot .txt seed record and a
.bak copy. A missing .txt falls back to the .bak. A malformed primary or
mismatched name blocks loading and copying. New shuffled files also write a
.required marker. With the marker present, losing both records blocks Start
and Copy. Earlier saves without a marker and transfers that omit all three
files cannot be distinguished from standard games. Keep the full directory.

## OoTR menu alignment and current coverage

Use [OoTR stable](https://ootrandomizer.com/generator) and its
[section order](https://github.com/OoTRandomizer/OoT-Randomizer/blob/v9.1/data/settings_mapping.json)
as the reference. The 3DS runtime uses its own placeable checks and codes.
A matching seed number on the website will produce a different world.

| Menu | Available in this build |
|---|---|
| Settings Presets | Six numbered slots per quest bank for settings, exclusions, starting inventory and VR options. |
| Main Rules → Open | Forest, Kakariko Gate, Door of Time, Zora's Fountain, Gerudo's Fortress and the Dungeon Boss Shortcuts, with the reference's choices and defaults. |
| Main Rules → World | Starting Age, Shuffle Interior Entrances and Randomize Overworld Spawns. Simple Interiors covers supported paired houses and the lake lab. All Interiors adds Link's house. Only the opening spawn changes. Savewarps stay native. |
| Main Rules → Shuffle | Shuffle Kokiri Sword. New files include the early chest pool, dungeon gear, local maps and compasses, and separate supplies by default. |
| Main Rules → Shuffle Dungeon Items | Independent Maps and Compasses. Each supports Remove, Start With, Vanilla Locations and Own Dungeon. Placement is limited to local guide chests. |
| Detailed Logic → General | Guarantee Reachable Locations: All, All Goals or Required Only. |
| Detailed Logic → Exclude Locations | Move checks between two lists. Only the early 13 Normal or 14 MQ checks are covered. Exclusions prevent early tools in those chests. Turning off Shuffle Kokiri Sword removes its check. |
| Starting Inventory | 16 equipment labels, 18 starting item labels and all 12 songs. Starting Hearts supports 3–20. Other also includes consumables, a full wallet and up to 10 additional random items with six type exclusions. |
| Other → Gameplay Changes | Damage Multiplier, Starting Time of Day and Hero Mode. A custom time, adult or outdoor start skips the opening. |
| Separate VR options on seed entry | Skip opening cutscene and Enemy shuffle. These have their own reset independent of Settings. |

The OQ12 starting pool uses the native 3DS upgrades. Wallets stop at 500.
Giants Knife and Biggoron Sword share a slot. Bottles, trade items and
ocarina buttons remain outside the pool. Extra random grants are determined
by the seed, quest bank and chosen starting items. Each health draw adds one
container. A junk draw gives 50 rupees. The generator rejects requests that
exhaust the supported pool. Presets keep the rules, so changing the seed can
change the draw. The pause tracker counts the resolved grants.

In supported shuffled chests, starting tools replace duplicate tool rewards
with rupees. The game still gives its original story rewards. Heart pieces and
containers in the rest of the world have not been rebalanced.

Damage Multiplier defaults to Normal. Half, Double and Quadruple scale
incoming damage before the usual Master Quest and Double Defence modifiers.
Half rounds odd damage up to the next health unit. OHKO defeats Link even
with 20 hearts and Double Defence. Fairy revival still uses the game rules.
Hero Mode replaces recovery heart drops from enemies and objects with green
rupees, following the full-health drop rule. Placed hearts, chest items,
healing and scripted costs do not pass through these overrides.

On the seed screen, open Settings Presets, choose a slot and press Save.
Use Load to apply a slot to the current setup, then Back to edit settings or
choose a seed. Loading keeps the entered seed number. Overwrite and Delete
require confirmation. Each preset has its own `ocarinaquest_preset_normal_N.txt`
or `ocarinaquest_preset_mq_N.txt` file beside the game saves. These hold no
seed or player data. Changing or deleting a preset leaves existing games alone.
The game checks a preset's format when it loads and validates the route when
the player chooses Validate seed.

Run `python tests/check_ootr_menu.py path/to/OoT-Randomizer` against v9.1
to compare supported labels and check the chest names against scene and flag IDs.
The headset uses paginated lists and cycling controls. Full search, PC presets and
settings string import are pending. No per-item, regional door or Mido shuffle
buttons appear. There is no Master Quest layout randomization.

**Remaining gaps** include the wider reward pool, detailed key spending,
NPCs, songs as rewards, shops, tokens, pots and crates, world access and
bridge rules, goals, tricks, broader exclusions, hints and the remaining
entrance families. Starting grants do not replace vanilla cutscenes.
The route search assumes the normal progression path remains available
even if the player gets a spell or song early. It cannot prove that every
order of using a warp song is safe.

OQ8 adds compatible enemy species swaps. OQ9 adds exclusions and the clock.
OQ10 adds starting grants. OQ11 adds map and compass policies and wallet refills.
Codes use 16 digits for the earlier rules and
species mixing, 24 for exclusions or time, or 32 for inventory, guide or wallet settings.
OQ12 codes start with zero and use 48 digits for the extended inventory,
starting hearts or extra random grants. Presets with these fields use OQP2.
OQ14 and OQP4 add the settings above. Their codes start with 06 for Normal or
07 for Master Quest and only hold what differs from a new game's defaults.
OQ13 adds non-default damage and Hero Mode with the same 48-digit length.
It uses bit 31 of the serialized pool for Hero Mode and the upper part of
the 10-digit starting flags for damage. Presets with gameplay rules use
OQP3. Defaults keep the old formats and code values.
The first digit selects the keypad length. Test imports in the matching
quest bank, including importing an older code after editing new options.

The enemy shuffle changes existing room records in memory. A room object
can change only if the supported spawns sharing it can all change together.
Variants keeps the earlier Keese and Wolfos rules. Dungeons and All areas
mix compatible species and some behaviour variants. Bosses, scripted pairs,
dynamic spawns and special room dependencies still limit coverage.
Run `vr_randomizer_enemies_test.cpp` with C++20 for synthetic rollback and
mode checks. Optional stdin fixtures have one record per room setup with
decimal scene, quest, object count, actor count, object IDs and eight
unsigned 16-bit words per actor. Use local room data for this test.

Local test results for this revision

- Both fixed layouts passed legacy default generation for seeds 1 through 999999.
- The grant tests cover all 16 map and compass combinations in both layouts,
  share codes, seed file reload, wallet changes and rollback after failed writes.
- The route suite passed 114,688 cases, including 16,384 runs of paired
  seeds with shared guide, wallet, sword, interior and exclusion settings.
- Preset tests cover all twelve slots, overwrite, deletion, malformed files,
  separation of layouts and preserving a saved preset on a failed write.
- The room test sampled 64 seeds. After excluding the tower, 518 spawn
  records across 203 of 619 room setups changed at least once. These
  include parameter changes as well as species changes. The test counts
  room data. Actual room clears require playtesting.

On Quest, check menu readability, first load and reload, both ages, clock,
starting equipment, songs, spells, consumables, copied files and the
pause share code. Check combat, room clears and exits in shuffled rooms.
The standalone tests cannot detect a blocked doorway or a bad landing.

## Earlier builds

The rest of this document describes historical controls and legacy seed behaviour.

## OQ7 playtest

- **Adventure → Adult regions** selects one of four outdoor starts by seed.
  Two are in Kakariko, one is at Lon Lon Ranch and one is at Lake Hylia.
  Turning it on with Child selected switches the starting age to Adult.
  With Random age, child rolls still use the house or the forest start.
  Selecting Child clears Adult regions. The original return action remains
  available outdoors. The search assumes immediate return without adult loot.
- **Doors → Include Kokiri** exchanges three ordinary Kokiri rooms with
  three regional interiors. This enables Mixed interiors. Disabling Mixed
  interiors clears Include Kokiri. Link and Mido keep forest entrances.
  The silo and rear ledge stay fixed. Normal and MQ use the same door plan.
- Only the new options need OQ7 records. Keypad prefixes 3 and 4 encode
  these combinations using 16 digits. Prior codes retain their original
  meaning. Avoid downgrading a file once it uses OQ7 rules.

New-file validation and code import now explore the actual paired door
table and the supported reward pool. The search iterates over both ages,
day/night access, eight tools, story events and native key budgets. It
requires all selected checks, both ages' interior access and a route to
the final fight. Existing save records use the original placement algorithm.

Run `vr_randomizer_progression_test.cpp` alongside the original test.
The route suite covers 90,112 combinations across the two layouts. Negative
cases include broken return routes, missing events or keys, no time passage,
a duplicated interior and the Bow behind its own gate. PC playtests used
the code entry screen to start Normal seeds 123453 and 123456, and MQ
seeds 123454 and 123455, with all four adult exterior spawns observed.

### Paired entrance checks

Isolated PC runs loaded copies of four fresh regional adult files with rules
`0x3dfffff`. Each exterior loaded its shuffled door table. The test warp then
loaded the destination at the recorded entrance. The interior exit pointed
back to the exact start spawn. The save binary, seed, backup and required
marker stayed byte-identical for each file.

| Quest | Seed | Start | Outdoor door | Interior entrance | Return spawn |
|---|---:|---|---|---|---|
| Normal | 123456 | Lake Hylia | 0043 | 02F9 | 03CC |
| Master Quest | 123455 | Lon Lon Ranch | 02F9 | 004F | 042F |
| Normal | 123453 | Kakariko | 02FD | 004F | 0349 |
| Master Quest | 123454 | Kakariko | 0550 | 004F | 04EE |

The standalone regression now checks these four traces in both layouts.
Still check the doors on foot in both directions, including at night. Test
spawn facing, collision and the child return after collecting an adult item.

**Limits.** New games now also pass the room-by-room rules described in the
handoff under World logic. This paragraph describes the older search, which
existing files still use. The model groups fixed rooms and vanilla objectives into
milestones. It assumes normal resource renewal, fixed dungeon key routes,
native NPC rewards and success at combat and puzzles. It counts guides
and supplies conservatively. It does not simulate individual key spends,
optional trades, every dungeon death or every cutscene. This is a beta
route check. A full playthrough of both layouts is still needed before
widening the pool to one-way exits, keys, NPC rewards or dungeon entrances.

## OQ6 playtest

The new rules are optional. Existing presets, OQ1–5 codes and item placements
are unchanged. OQ6 records retain the rules for the slot. Version 2 share
codes keep the 16-digit keypad and encode quest and the high rule bit together.

- **Adventure → Starting age** cycles through Child, Adult and Random. Random
  resolves from the seed independently of the quest and reward pool. Adult
  skips the introduction and starts with a temporary Master Sword. The
  Forest start option works with either age.
- **Pause → Game → Randomizer → Return as child** requires a second press.
  Use it outdoors, at home or in the Temple of Time, while free to move.
  It sends Link home, clears adult button assignments and removes the loaned
  sword. The next change to adult follows the ordinary story. Once the Light
  Medallion is acquired, the shortcut is unavailable. Save normally to keep
  the change. The solver assumes an immediate return and no early adult loot.
- **Doors → Mixed interiors** puts the carpenter's house, House of Skulltula,
  stable and Lakeside Laboratory in one cycle. Kakariko Village adds Impa's
  front door and Lon Lon Ranch adds the ranch house. The cow ledge and silo
  entrances stay fixed. Without mixing, the two local rules work as before.
  Kokiri Forest stays separate to keep the early checks accessible.

The standalone tests check inverse exits and cycle membership for every seed
and all four mixed-pool sizes or combinations. Isolated PC runs with seed
123456 tested the Normal house and MQ forest adult starts, saving and
reloading as adult, then returning through the pause action from the house
and the Temple of Time. A test warp also checked the laboratory exit.
These checks do not cover every time of day, the timed trade quest,
dungeon deaths, the later pedestal sequence or a complete playthrough.

## OQ5 playtest

Choose First adventure, Chest hunt, Doors only or Full shuffle. The original
Full shuffle preset keeps the OQ4 rules. Choose the additional rules on the
Adventure tab. A 16-digit code stores quest, seed and settings with a check
digit. It contains no player name or progress. Enter it in the same quest.
Use at least one shuffle and validate before starting.

- Extra chests adds a separate supply pool of 11 Normal or 10 Master Quest
  checks, for up to 48 chests in either quest. These cannot hold tools.
- Enemy variants changes individual Keese and Wolfos at 34 Normal and 32
  Master Quest spawn records. Species, locations and room-clear logic stay
  fixed. Fire Keese, invisible enemies and switch-bound Wolfos are excluded.
- Skip opening, 50 rupees and Deku Shield apply at the initial child start
  only. The shield is owned. The player chooses whether to equip it.
- Forest start chooses one of four native Kokiri Forest house exteriors by
  seed. It skips the opening and Saria's balcony greeting so Link stays at
  the new location. The house doors are a separate setting. Death and
  savewarps retain their ordinary destinations.
- The pause tracker can show hints by area. Door-only games have no
  shuffled chest totals. Existing seeds keep their earlier rule versions.

The generator checks the supported pools and door permutations. A passing
seed is not proof of an end-to-end playthrough. Arbitrary starting regions,
unrestricted age changes, dungeon and one-way entrance shuffles, shops, songs and boss
rewards still need 3DS progression and save checks.

## What works in the beta

| Feature | Current scope |
| --- | --- |
| File select | Choose a new adventure, enter or roll a seed from 1 to 999999, select item groups and validate before creating the file. |
| Chest rewards | 13 Normal or 14 Master Quest checks in Kokiri Forest, Mido's house and the first three dungeons. The room hook matches scene, coordinates and original chest parameters. |
| Item choices | Kokiri Sword, Slingshot, Bomb Bag, Boomerang, recovery hearts, Deku Shields and rupees. |
| Maps and compasses | Three optional groups add up to 20 checks. Each pair stays in its original dungeon. |
| Dungeon gear | A separate four-chest pool swaps the Fairy Bow, Hammer, Lens of Truth and Iron Boots. All options together cover 37 Normal or 38 Master Quest chests. The Hookshot and Longshot stay in order. |
| Forest doors | Shuffle four ordinary Kokiri houses. Move home optionally swaps Link's house with another house. The opening stays in Link's house and the exit changes. Both ages share the paired routes. |
| Kakariko doors | Shuffle the carpenter's house, House of Skulltula and Impa's front door within the village. Keep the cow entrance fixed. |
| Ranch doors | Exchange the stable and ranch house entrances. Keep the silo fixed. |
| Persistence | Per-slot seed files for all six slots, with name matching, format checks, copy and erase handling, and a tracker on pause. |
| Logic | The generator checks inventory counts and the four early tools in acquisition order. It assumes ordinary access to a shield and renewable rupees. Later guide pairs cannot grant progression. Gear becomes available after all four early tools. The Bow must be in Forest Temple or Ice Cavern to keep Fire Temple and the return to childhood for the well reachable under the model. |

## Evidence and limits

Run from this directory with assertions enabled.

```sh
g++ -std=c++17 -O2 -Wall -Wextra vr_randomizer_test.cpp -o /tmp/vr_randomizer_test
/tmp/vr_randomizer_test
```

The standalone tests passed every default seed in both layouts and sampled
four seeds for each of 32,768 setting combinations per layout, including
expected rejections. All seeds passed the forest permutation and inverse
checks. Tests also exercise seed files, tracker counts, room edits, exit
rollback and synthetic route failures. Of 24 permutations of dungeon gear,
12 pass the Bow requirement. The generator selects among the 11 that
change at least two chests. OQ4 adds village, ranch and gear settings.
OQ3 keeps its original forest routes. OQ1 and OQ2 retain vanilla doors.

All 37 Normal and 38 Master Quest chest signatures matched unique room
records in the local 3DS data. Isolated PC checks covered the following.

- Created and reloaded new files in both layouts using seed 123456 and all
  15 settings. Each retained its OQ4 record and applied the same shuffled
  exit from Link's house on reload. Repeated on BL with only the .bak
  record copied into each isolated reload. Both changed exit 0211 to 0447.
- Created and started a Standard Normal file on BL. No seed record was
  created and no room or exit was shuffled.
- Opened shuffled chests in Mido's house with the relevant inventory entries
  cleared in a disposable test run. The sword and Boomerang were added for
  seed 123456 and the Bomb Bag for seed 7.
- Opened the Normal Ice Cavern Iron Boots chest on seed 7 and received
  the Fairy Bow, a quiver and 30 arrows. The test used an already cleared
  room with the chest, Bow and quiver reset. It did not test the trip to
  the chest or the Wolfos fight.
- Entered the carpenter's house through Impa's front door as a child and
  the stable through the ranch house door as an adult. The interior exit
  tables pointed back to the corresponding exterior doors.

The model assumes the unchanged game supplies the bottle, blue fire,
Hookshot and story events. It does not simulate the entire game.
The [N64 Ice Cavern](https://github.com/OoTRandomizer/OoT-Randomizer/blob/Dev/data/World/Ice%20Cavern.json)
and [MQ reference](https://github.com/OoTRandomizer/OoT-Randomizer/blob/Dev/data/World/Ice%20Cavern%20MQ.json)
inform the Bow placement rule. Verify access in both 3DS layouts before release.

## Recommended order

1. **Verify the existing pool in game.** In an isolated build, log expected
   and observed checks for both layouts. Test every supported chest, opening
   animation, inventory change, tracker update and reload. Exercise create,
   copy, erase, corrupt or missing seed data, and a same-name replacement
   save. Include seed files in backup and restore. Check ordinary files stay
   unchanged when switching between builds.
2. **Refine the milestone graph to room level (done for new games, 19 December; see the handoff's World logic).** Record regions and exits by age, time,
   inventory, dungeon layout, event flags and keys. Use the N64 logic as a
   reference and verify each route against 3DS scenes. Simulate collection
   until no new checks open, then require the ending and every mandatory
   check. Keep previous seed formats reproducible.
3. **Extend starting position and age coverage.** Check death, savewarp,
   the pedestal and late-game story flags for both ages. Verify time access
   and renewable supplies before extending the list of starts.
4. **Expand paired interior doors.** Walk each shuffled door pair in both
   directions and test spawn facing, both ages, time changes and returns.
   The independent preflight test uses a six-region example.
   OQ7 also runs the game-specific progression search at creation.
   Expand to dungeons, grottos and one-way transitions once their special
   return paths and cutscenes are covered.
5. **Expand item sources.** Add keys, songs, NPC gifts, boss rewards,
   shops and other event checks in batches. Each needs a stable check ID,
   correct grant and completion flags, VR presentation and a progression
   rule. Validate representative seeds on PC and Quest after each batch.
