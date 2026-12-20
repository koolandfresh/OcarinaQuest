# OcarinaQuest VR randomizer implementation notes

December 2026 · Quest 3 and PC

The [searchable field inventory](vr_randomizer_coverage.html) lists every mapped setting of the reference with its state. The [beta notes and older playtest traces](vr_randomizer_status.md) are history.

## Where things stand

| Order | State |
|---|---|
| 1 · Checks and awards | Done. 712 named checks, one award path. |
| 2 · World logic | Done. Every new game is proved by the reference's own rules. |
| 3 · Entrances and starting age | Done in code and tests. Some ways were not walked in the game, see [Not checked](#not-checked). |
| 4 · Dungeon logic and goals | Done. Master Quest layouts stay unmixed by the user's decision. |
| 5 · Full item pool | Done, with named presets. |
| 6 · Logic controls and hints | Done. Glitchless only, see [tricks](#to-do-not-implemented-tricks-and-glitches). |
| 7 · Other options | Done, but for those under [Left out](#left-out). |
| 8 · Options and sharing | Done: random settings, share codes, presets by name, a file's own details page and a spoiler log as JSON. |
| Enemies | Stalfos, Armos, blue Bubbles and the waiting Freezards joined the shuffle, Baby Dodongos and Like Likes can appear elsewhere. 579 spawns in 221 room setups, 518 in 203 before. Files made before the full item pool keep the enemies they had. |

### Checked in the game

On the PC with a fake headset, 19 and 20 December 2026. Each was a short run on a copied or newly made save, looked at in pictures and in the log.

| Part | What was seen |
|---|---|
| New games | Made, named, saved and started from the menu in both quests. Settings, presets by name, share code, area picker, the file's own page and its spoiler log. |
| Items | Chests, a heart piece, a boss heart, a fairy fountain's gift, a cow, a shop, a Deku Scrub's sale, Anju's gift, loose rupees, pots, a flying pot, small and big crates, beehives, invisible items, the Ice Cavern's silver rupees with their count, a token, songs, trade items, an ice trap, beans. |
| Ways | Interiors, grottos, dungeons, spawns and all kinds of warp songs, each to another place and back. |
| Goals | Rainbow Bridge with one Spiritual Stone, Light Arrows scene. The castle without trials loads. |
| Help | Hints from gossip stones with and without the Mask of Truth, the altar, Ganondorf, the owl, the frogs, the carpet merchant, the Poe buyer and the theatre, the tracker. |
| Shortcuts | Scarecrow at the lake and in the Spirit Temple, Blue Fire Arrows on red ice and on mud walls, cucco count, Bunny Hood, chest speed. |
| Enemies | The wider shuffle in the Forest and Spirit Temples: the new kinds appear, move and attack. The enemies which VR adds to the adult's Hyrule Field (`VrFieldEnemies`) are not in the area's own list, so the shuffle leaves them as they are. They hold no check and no rule counts on them. |

### Not checked

Nothing of orders 3 to 8 has been played on the headset yet. These are covered by the test programs but were not walked through in the game:

- **Ways:** owl drops, blue warps to another dungeon, saving beside a boss and reloading, falling or dying right behind a shuffled door, the joined Market with the overworld shuffled, the trials cave with grottos shuffled. The three ways which only Dungeons with Ganon's Castle or an odd age open: an adult at the Deku Tree, an adult in the well, a child in the Fire Temple.
- **Prizes of games:** both prizes of Dampé's race, horseback archery's second one, the bowling alley, the fishing pond with the loach, the treasure chest game with its keys shuffled.
- **People:** the mask shop, the Big Poe buyer, the cursed family, the boat in the Shadow Temple, trade timers, Fado's trade in the Lost Woods.
- **Things:** Goron City's spinning pot and the Shadow Temple's, a third wallet step, Bombchu drops, silver rupees in other places than the Ice Cavern.
- **Others:** the open barrier of the castle without trials, dungeons completed beforehand in a new game, the fortress choices, boss key shortcuts, a withheld bottle, copying a randomizer file, the charged sword strike since the spin was taken out.

### Left out

| Reference setting | Why |
|---|---|
| Logic Rules, Enable Tricks, Enable Advanced Tricks | The user's decision: they do not work properly in VR. |
| Enable Specific Glitch-Useful Cutscenes, Easier Fire Arrow Entry, Fire Arrow Entry Torch Count | Only of use together with tricks. |
| Master Quest dungeon mixing (three settings), Map gives Master Quest info | Deferred by the user. |
| Chest, pot and crate textures, Key Appearance Matches Dungeon | Would need new models or textures. Chest sizes work. |
| Fix Broken Drops | Neither drop is known to fail in the 3DS game. The solver counts on none of them. |
| Shuffled Mask Shop hints | The mask shop is not shuffled by the reference's own rules here. |
| Ocarina notes as starting items, a third wallet from the start | Not offered. |

### Where this build differs from the reference

- Empty pots and crates which join the pool hold junk, not nothing. The pots, crates and other objects are those of the 3DS rooms, which lack some of the N64's.
- The hints' wording and how many of each kind a distribution has are this project's own. The reference's hint files were not used.
- With the treasure chest game's keys shuffled, its Lens preview is hidden.
- Bombchu packs are sold from the start of a full pool game with the bag.
- Hearts from the start leave every heart piece and container in the pool.
- A loose ice trap looks like a heart piece whatever its appearance setting says.
- Items with a limited range go first, then one major item per dungeon. About one random mix of settings in thirty has no room for what it asks. The menu then says that no valid shuffle was found.

### Files a player can see

Presets and spoiler logs lie in the save-data folder, not beside `vr.cfg`:

- `randomizer_presets/<Name>.cfg`, one line for each setting which differs from the defaults. Files put there by hand show up in the list.
- `randomizer_spoilers/seed_<seed>[_master_quest]_file_<n>.json`, written only by **Save Spoiler Log** on a file's Randomizer page. It follows the reference's own log: `settings`, `trials`, `songs`, `entrances`, `locations`, `gossip_stones`, and with a leading colon what is for the reader alone, such as `:seed`, `:share_code`, `:goals` and `:playthrough`.

## What is done, in detail

### Location registry and seed report

`oot3d_vr_randomizer_locations.h` names 420 checks under the reference's names: 305 chests, 35 freestanding items, eight boss hearts and 72 gifts. An ID is source, quest bank, scene and flag, so it does not depend on table order. A `static_assert` rejects a repeated entry or an unlisted pool check. The exclusion menu takes its names from here. **Only the 91 chests which CE already shuffled are in a pool** (48 for each layout, with the five Kokiri Forest chests shared). Songs, tokens, shops, scrubs, pots and the other sources have no IDs yet.

`oot3d_vr_randomizer_report.h` builds a JSON report from a seed and its rules. The game does not include it. The tool opens save records for reading only and prints to the console.

```sh
g++ -O2 -std=c++20 vr_randomizer_report.cpp -o report
./report 4612345662914556                  # share code
./report mq 123455 0x3dfffff               # layout, seed, pool, excluded, starter, extras
./report --saves path/to/savedata 5        # slots 0-2 Normal, 3-5 Master Quest
```

It lists each check with its assigned and awarded item, the entrances and returns, the start, the steps of the search, one sufficient route to the ending, the model's assumptions and a reason when the rules or placement fail. The exit status is 2 for a seed which cannot be played.

Verified against the code of 7b4eb8ec with 16,008 seeds and rule sets, including the four PC examples. Placements, codes, chest lookups, entrances and starts were identical in Linux and Windows builds. `vr_randomizer_report_test.cpp` covers 3,600 rule sets, a self-locked Bow, invalid returns, an unreachable ending, excluded progression and reading old records without a change on disk. The Android compiler builds the same code. It has not been run on the headset.

The 3DS room data has a Recovery Heart in Spirit Temple First Mirror Left Chest, where the N64 reference lists an Ice Trap. The reference check records that exception.

### Common award path

`oot3d_vr_randomizer_awards.h` turns a reward into the game's own get-item entry at the moment Link collects the check. The game still shows the item, stores it and sets the flag. No state is kept on disk, so interrupting, reloading or copying a file cannot repeat or lose an award.

| Case | Rule |
|---|---|
| Progressive rewards | Ten logical IDs from `0x80`: Hookshot, Strength, Bomb Bag, Bow, Slingshot, Wallet, Scale, Sticks, Nuts, Ocarina. Each gives the next step. One copy too many gives the best step again. |
| Lesser item found late | Gives the better one again. The game itself would store the lesser one over it. |
| Ammunition without its weapon | Blue rupee, as in the game's chests. |
| New bottle with four owned | The offer is withheld and the check stays uncollected. The game would write over a full bottle. |
| Bottle refill with none empty | Blue rupee. The game would write over a bottle or add a free one. |
| Heart at 20 hearts | Blue rupee. |

`Awards::Offer` in `oot3d_vr_randomizer_files.h` runs at `Actor_OfferGetItem` (EUR `0x003724DC`) for chests, freestanding items and boss hearts. `Awards::Present` (`0x00354940`) makes a replaced item show its message even if Link already has one. Standard files never reach the rules.

Files from before the full item pool keep their rules, seeds and codes. `check_award_rules.py` runs the rules on random saves through the game's own `Item_Give` and obtainability code in an emulator. It needs a private `code.bin` and the `unicorn` package:

```sh
g++ -O2 -std=c++20 vr_randomizer_awards_test.cpp -o awards-test && ./awards-test
python check_award_rules.py path/to/code.bin ./awards-test 3000
```

On a PC build, `TRIAEVUM_VR_TEST_AWARDS=0200601E=80` gives that check that reward in a randomizer file, using the check's ID and the reward in hexadecimal. The log has one line for each check as it is offered.

**Verified.** The rules matched the game's own code on 3,000 random saves with 110 rewards each. Five live PC runs on copied saves, 19 December:

| Check | Reward | Result |
|---|---|---|
| Death Mountain Trail heart piece, no hookshot | Progressive Hookshot | Hookshot |
| The same, Longshot owned | Progressive Hookshot | Longshot again, with its message |
| Mido's top left chest, no bow | Progressive Bow | Bow and 30 arrows |
| The same, nothing overridden (Normal seed 123456) | The seed's Bomb Bag | Bomb Bag and 20 bombs |
| The same in a standard file, with the test switch set | Ignored | The game's own item, rules never reached |

What came out of it for the full item pool: gifts, shops, scrubs and cows are told apart by their actor, because they share scenes and items. Keys, maps and compasses go to the dungeon they belong to. Songs, medallions, magic and tokens have award code of their own. Loose items show what they are.

A chest turns seeds into a blue rupee until Link has picked up his first seeds. This is the game's own rule.

### What the unit tests cannot find

Three faults of 20 December passed every unit test, because the tests used the same wrong assumption as the code: an address, a room setup, a name. Each showed at once when one real object was used in the game. Try one real object of every kind after a change to how the game is read. `TRIAEVUM_VR_TEST_THINGS=1` writes to the log how each object is recognised, and `TRIAEVUM_VR_TEST_FETCH` brings one to Link.

### Scope

- The randomizer shares the game runtime across PC and Quest. Standard files use the original progression.

### To do, not implemented: tricks and glitches

Every seed uses glitchless logic with tricks disabled.

- **Enable Tricks** (`allowed_tricks`): 185 of the reference's 186 tricks have a rule in `oot3d_vr_randomizer_logic.h`, so the solver could honour them. Each would first have to be tried in VR.
- **Enable Advanced Tricks** (`advanced_allowed_tricks`) and the *Advanced* choice of **Logic Rules**: these also need the reference's glitched world files, which are not in the audit folder.
- ***No Logic***, the other choice of **Logic Rules** (`logic_rules`): such a seed may only be possible with glitches. With Glitchless alone left, the menu has no Logic Rules line.

- **Enable Specific Glitch-Useful Cutscenes** (`useful_cutscenes`), **Easier Fire Arrow Entry** (`easier_fire_arrow_entry`) and **Fire Arrow Entry Torch Count** (`fae_torch_count`) only serve tricks.


### World logic

`make_world_logic.py` reads the pinned reference's 38 rule files and writes `oot3d_vr_randomizer_logic.h`: 341 regions, 693 exits and 881 places for Normal, 355, 715 and 889 for Master Quest. `oot3d_vr_randomizer_world.h` searches them by age, time of day, items, events, water level and keys. `oot3d_vr_randomizer_proof.h` turns a seed into such a world. Do not edit the generated header by hand.

| Function | Used for |
|---|---|
| `Progression::Validate` | The milestone search. Existing records, codes and reports still load with this alone. |
| `Logic::Proves` | The room-by-room search of one placement. |
| `Logic::Validate` | Both of the above. Every **new** game must pass it: a typed seed, a rolled seed and an entered share code. |
| `Logic::NextSeed` | The next seed which passes, for Roll seed. |

**Keys.** A player may spend small keys in any order. The search opens a locked door only if it opens in every order a player could choose. `CertainDoors` enumerates those orders for each temple.

**Two findings from the new rules:**

- **Master Quest: some seeds made before this change cannot be finished.** Deku Tree MQ After Spinning Log Chest stands behind a Song of Time block. The 3DS room has that block (actor `0x1D1`) at the chest's position. The milestone search treated the chest as free, so a seed could put the Slingshot or another needed tool there. With the menu's default rules, 97 of the first 400 Master Quest seeds now fail, starting with 2, 6 and 9. No Normal seed of the first 400 does. Existing files keep their placement, so an affected file stays stuck. The report tool gives the reason `not-proved`. Opening that block in affected files would rescue them. It has not been done.
- **Normal Fire Temple: one lock could waste the only early key.** The reference removes the lock of the door from the lobby to the boss key loop. `OpenSpareDoor` in `oot3d_vr_randomizer_files.h` now does the same in randomized Normal files. Standard files and Master Quest keep their locks.

**Verified on 19 December:**

| Check | Result |
|---|---|
| `check_world_logic.py`, the solver against the reference's own search | 9,120 random worlds agreed, with random settings, tricks, items and exits |
| Ten deliberately broken solvers | All caught by that comparison or by the world test |
| `vr_randomizer_world_test.cpp` | No time passing, no Master Sword, a self-locked item, a circular pair and wasted keys are refused. Random players never failed to open a door the search called certain. |
| Existing seeds | 16,008 manifests identical to before |
| PC, Master Quest seed page | Seed 2 is refused with "No valid shuffle. Try different settings or another seed." Seed 1 is accepted. |
| PC, Fire Temple lobby, copied file without a key | The old build stays at the lock. The new build opens the door and Link walks through. A standard file keeps the lock. |

```sh
g++ -O2 -std=c++20 vr_randomizer_world_test.cpp -o world-test -lpthread && ./world-test
python check_world_logic.py path/to/ootr-parity-audit ./world-test 160    # 160 worlds for each of six kinds
```

**Not done:**

- No complete route from the solver has been played from start to finish on PC or Quest. Nothing here has run on the headset.
- The rules also know night tokens, which wait for shuffled Gold Skulltula tokens.
- The rules describe the N64 game. Differences in the 3DS rooms are only found by checking them. The Deku Tree block and the Fire Temple lock were checked.
- An adult start is proved as the child's game. Nothing found before the return is relied on.
- Chests with the same item are interchangeable to the solver. A Deku Shield from a chest is not counted, because it burns.
- The proof takes about 10 ms for a seed on PC. It has not been timed on Quest.

### World settings

Eight reference settings now work from the menu to the game. Each has one fixed place in `oot3d_vr_randomizer_settings.h`. The empty set is the unmodified game, so every earlier file, preset and code reads as it did.

| Setting | What the game does |
|---|---|
| Forest | Closed Deku and Open Forest move the boy at the forest's exit. Open Forest also sets Mido's flag. |
| Kakariko Gate | Open from the start, or once Link has Zelda's letter. The mask shop opens with the letter. |
| Door of Time | Six choices. The last is the unmodified game, which needs the three stones, the Ocarina of Time and its song. |
| Zora's Fountain | King Zora stands aside for the adult or always. Always Open takes Ruto's letter out of the game. |
| Gerudo's Fortress | One carpenter to free, or all of them freed with the membership card. |
| Dungeon Boss Shortcuts | Off, chosen dungeons, all or a random set. With the Shadow Temple's shortcut Link starts with two of its keys. |
| Guarantee Reachable Locations | All, All Goals or Required Only, for new games. |

`oot3d_vr_randomizer_gates.h` sets the story flags before a place loads, and lends a flag for a single test where the game would otherwise remember it. `oot3d_vr_randomizer_menu.h` holds the settings pages as a table. `check_ootr_menu.py` compares each name, choice, order and default with the pinned reference.

Records use `OQ14` and presets `OQP4`. Share codes start with `06` for Normal and `07` for Master Quest and only store what differs from a new game's defaults: 16 digits for the defaults, 56 at most in 600 random sets. All earlier codes are still read. Neither format has been in an installed build.

Live on the PC build, each with a finished file whose story flags were put back to the start:

| Setting | Choice | In the game |
|---|---|---|
| Forest | Closed Forest | The boy blocks the exit and Mido blocks the Deku Tree's path |
| Forest | Closed Deku | The boy stands aside, Mido stays |
| Forest | Open Forest | Both stand aside, Mido at the end of his own path |
| Kakariko Gate | Closed Gate | Shut, also once Zelda's letter was found |
| Kakariko Gate | Zelda's Letter Opens Gate | Shut without the letter, open with it |
| Kakariko Gate | Open Gate | Open |
| Door of Time | Song of Time | Shut until the song |
| Door of Time | Open, or 3 Spiritual Stones with all three | Gone |
| Door of Time | 3 Spiritual Stones without them | Shut |
| Zora's Fountain | Default Behavior (Closed) | King Zora in the way |
| Zora's Fountain | Open For Adult | Moved aside for the adult, in the way for the child |

Not tried in the game yet: the altar's three choices with the Ocarina of Time, both fortress choices and the boss shortcuts. Their flags come from the room files of both quests and from the game's own checks.

### Full item pool

`oot3d_vr_randomizer_fill.h` makes the reference's whole pool for either layout and places it by the world rules: shop goods, boss rewards, dungeon items, whatever may only lie in one part of the world, songs, one major item per dungeon, progression, priority items and the rest. `check_item_pool.py` compares the pool with the reference's `get_pool_core`.

Houses and holes have no area of their own in the reference's map. `UsualAreas` in `oot3d_vr_randomizer_entrances.h` gives them the land around them, for the location picker, the tracker, the spoiler log and the hints.

`vr_randomizer_mix_test.cpp` tries every choice of every setting alone in both quests, and random mixes of many. It found two faults, both fixed on 20 December: shuffled shops together with any shuffled entrances never made a game, and neither did silver rupees in the overworld.

`oot3d_vr_randomizer_handover.h` gives the items in the game. It hooks the offer of an item, the moment Link takes it, what a scene stores, what the text says, and the steps of a few actors. A hook of the static recompilation only works at the first instruction of a compiled block.

Pots, crates, beehives, silver rupees and loose or invisible items have no number of their own. `oot3d_vr_randomizer_rooms.h` finds each by its place in the room's list of actors. Many rooms have no list for the night or the adult, and the game then takes another one (`0x378ff8`). `SetupUsed` follows that rule with the table `OwnLists`. Without it, until 20 December, nothing in the Ice Cavern was recognised, nor were most outdoor objects at night.

### Timesavers and other options

`oot3d_vr_randomizer_timesavers.h` has what goes on during play. `oot3d_vr_randomizer_gates.h` has the story flags which are set as a game loads. `oot3d_vr_randomizer_melodies.h` changes the songs' two tables (`0x54C222` buttons, `0x54B5F2` notes) and the frogs' last song (`0x54C8B0`), and puts the game's own back for another file. With individual ocarina notes each song keeps to its own notes, because the world rules count on them.

`oot3d_vr_randomizer_babble.h` is Text Shuffle. It groups the messages by what their control codes do (ask, wait, close by themselves) and changes the words within each group. Messages which lead to another one, take a tune or show a number keep their own. With All Text Shuffled the hints move along.

## Reference and scope

The baseline is the pinned [OoTR 9.1 menu mapping](https://github.com/OoTRandomizer/OoT-Randomizer/blob/v9.1/data/settings_mapping.json), [field definitions](https://github.com/OoTRandomizer/OoT-Randomizer/blob/v9.1/SettingsList.py) and [starting items](https://github.com/OoTRandomizer/OoT-Randomizer/blob/v9.1/StartingItems.py).

| Gameplay tab | Implemented | Partial | Different | Missing | Deferred | Fields |
|---|---:|---:|---:|---:|---:|---:|
| Main Rules | 84 | 0 | 0 | 0 | 4 | 88 |
| Detailed Logic | 3 | 0 | 0 | 0 | 2 | 5 |
| Starting Inventory | 3 | 6 | 0 | 0 | 0 | 9 |
| Other | 36 | 2 | 0 | 7 | 3 | 48 |
| **Total** | **126** | **8** | **0** | **7** | **9** | **150** |

**The fields marked Missing and Partial are explained under [Left out](#left-out) and in the inventory.** Each dependent slider or list counts once. A complete location list may cost more engineering time than dozens of toggles. These figures measure menu coverage and give no percentage estimate of project completion. Implemented means that the behaviour exists in code and passed its automated test. None of it has been tried on the headset. Missing means the reference setting is unavailable, even if the base game already does something similar.

The other **112 entries** comprise 35 setup/output, 39 cosmetics, 35 audio and three additional entries for planned locations, the tricks message and a bingo URL. The inventory classifies these as two partial, one missing, 78 separate, 30 platform-specific and one interface message. They include real player features as well as desktop-only operations. Filtering to **Beyond gameplay** exposes them. Matching field IDs and labels does not imply compatible seeds, N64 patches or identical world generation.

## Rules for further work

Orders 1 to 8 are done as far as the table at the top says. Each new option needs its actual game behaviour, solver effect where relevant, UI dependencies, save or code representation, and a negative test for an unsafe combination.

**Enemy expansion can run alongside these steps.** Catalogue each placement by quest, scene, room setup, actor, object dependencies and required kill or drop. Check terrain clearance, water depth, flying height, required weapons, available ammunition, enemy counts and performance. Add dynamic or scripted encounters through tested encounter-specific handlers. Preserve clear triggers and avoid mandatory kills with no available damage source. Use an explicit exception list for unsupported enemies. Run live tests for locked rooms, return visits and both banks. The existing fixture counts alone cannot justify an “all enemies” claim. Before extending the overworld, correct 26 rows in the local `fixtures.txt`: scenes 96 to 99 there are 95 to 98 in the game (`spot15` to `spot18`). Runtime rooms and the encounter table use the right numbers.

**Beyond single-player gameplay.** Multiworld would require ownership, a delivery protocol, deduplication, reconnection and consistent copies. Planned placements require validation before generation. Bingo integration and cosmetic/music/SFX randomization need separate scope and 3DS mappings. Preserve positional audio, stereo comfort and gameplay cues. Decide separately how to handle desktop ROM/WAD, filesystem and patcher controls. These are listed in the inventory to make the difference visible. Avoid filling the headset menus with unusable file operations.

## Code map

Paths below are relative to `tools/oot3d/native_game_runtime` unless stated otherwise.

| Files | Start here for |
|---|---|
| [oot3d_vr_file_select.cpp](../oot3d_vr_file_select.cpp), [oot3d_vr_pause.cpp](../oot3d_vr_pause.cpp) | Seed keypad, presets, settings pages including `DrawPoolSettings`, exclusions, validation, tracker, hints and early return. |
| [Settings](../oot3d_vr_randomizer_settings.h), [menu](../oot3d_vr_randomizer_menu.h), [menu check](check_ootr_menu.py) | Every setting with its choices and place in the record. The pages as a table, and what depends on what. |
| [Item fill](../oot3d_vr_randomizer_fill.h), [entrances](../oot3d_vr_randomizer_entrances.h), [ways](../oot3d_vr_randomizer_ways.h), [plan](../oot3d_vr_randomizer_plan.h) | The pool, where it goes, which way leads where, and `Arrange`, which makes a game of a seed. |
| [Hand-over](../oot3d_vr_randomizer_handover.h), [grants](../oot3d_vr_randomizer_grants.h), [objects](../oot3d_vr_randomizer_objects.h), [rooms](../oot3d_vr_randomizer_rooms.h), [travel](../oot3d_vr_randomizer_travel.h) | What happens in the game: items, shops, pots and other objects, doors. |
| [Gates](../oot3d_vr_randomizer_gates.h), [timesavers](../oot3d_vr_randomizer_timesavers.h), [melodies](../oot3d_vr_randomizer_melodies.h), [babble](../oot3d_vr_randomizer_babble.h) | Story flags at load, shortcuts during play, other songs, shuffled text. |
| [Hints](../oot3d_vr_randomizer_hints.h), [sayings](../oot3d_vr_randomizer_sayings.h), [spoiler log](../oot3d_vr_randomizer_spoiler.h) | What the stones and people tell, its wording, and the log. |
| [oot3d_vr_randomizer.h](../oot3d_vr_randomizer.h), [progression](../oot3d_vr_randomizer_progression.h), [routes](../oot3d_vr_randomizer_routes.h) | The early chests of files made before the full pool, and their milestone search. |
| [Starting grants](../oot3d_vr_randomizer_starting.h), [codes](../oot3d_vr_randomizer_code.h), [presets](../oot3d_vr_randomizer_presets.h), [files](../oot3d_vr_randomizer_files.h) | Inventory and upgrades, serialization, legacy replay, per-bank storage and active save handling. |
| [Location registry](../oot3d_vr_randomizer_locations.h), [report](../oot3d_vr_randomizer_report.h), [report tool](vr_randomizer_report.cpp) | Permanent check IDs and names, developer seed report, failure reasons and victory trace. |
| [World rules](../oot3d_vr_randomizer_world.h), [generated table](../oot3d_vr_randomizer_logic.h), [proof](../oot3d_vr_randomizer_proof.h), [generator](make_world_logic.py), [reference comparison](check_world_logic.py) | Regions, exits and access rules, key orders, and the test every new game must pass. |
| [Award rules](../oot3d_vr_randomizer_awards.h), [rule test](vr_randomizer_awards_test.cpp), [game code test](check_award_rules.py) | Progressive rewards, duplicates, capacity and bottles, matched against the game's own item code. |
| [Encounter variants](../oot3d_vr_randomizer_encounters.h), [species mixing](../oot3d_vr_randomizer_enemies.h) | Compatible actors, scene allowlist, room object edits and rollback. |
| [Runtime frame](../oot3d_native_a32_window_frame.cpp), [Great Fairy](../oot3d_vr_great_fairy.h), [Ganondorf](../oot3d_vr_ganondorf_blood.h) | Native integration and CE presentation changes. |

## Reproduce and verify

Run the menu check from the repository root with a local copy of the reference data.

```powershell
python -B tools/oot3d/native_game_runtime/tests/check_ootr_menu.py ../ootr-parity-audit
```

The check passed four tabs, 124 settings with their choices and defaults, starter labels, 712 location names and the original rewards of the 91 pool chests. This covers the mapped subset. The separate HTML inventory was checked against the unique set of 262 fields in the reference mapping. Re-audit its statuses when the feature set changes.

Run native unit tests from the repository root in WSL.

```sh
cd tools/oot3d/native_game_runtime/tests
out=$(mktemp -d)
for t in vr_randomizer*_test.cpp
do
  g++ -O2 -std=c++20 "$t" -o "$out/${t%_test.cpp}" -lpthread && (cd "$out" && "./${t%_test.cpp}" | tail -n1)
done
```

The enemy test also reads the local rooms: `awk '$1 != 10' ootr-parity-audit/fixtures.txt | ./vr_randomizer_enemies`.

- The legacy default seed sweep covers 1–999999 in each bank. The tests also exercise settings, grant combinations, damage and drop behaviour, rollback, preset and seed persistence. The route test passed **114,688** modeled cases, including invalid-world rejection tests. The filtered enemy test gave **619 setups, 221 affected, 579 spawns**. Great Fairy and blood tests passed with the local cough frames supplied. These are automated checks.
- Prior PC examples in the beta notes include Normal **123453** and **123456**, MQ **123454** and **123455** with regional adult starts. Retain their settings as well as their seed numbers. Check the shuffled entrances on foot at night as well as by test warp.
- `check_world_logic.py <audit folder> <world test> 600 7` compares random worlds with the reference's own search. 3,600 matched on 20 December. What a shop sells brings its own demands there, as in the reference's `set_shop_rules`.
- A PC build follows these variables for a check in the game: `TRIAEVUM_VR_TEST_WARP` and `TRIAEVUM_VR_TEST_TIME` (where and when the run begins), `TRIAEVUM_VR_TEST_TAKE` (exits, holes and warp songs as the shuffled ways lead them), `TRIAEVUM_VR_TEST_PLACE`, `TRIAEVUM_VR_TEST_GRANT`, `TRIAEVUM_VR_TEST_GEAR_USE`, `TRIAEVUM_VR_TEST_SPAWN`, `TRIAEVUM_VR_TEST_SAY` (messages by number), `TRIAEVUM_VR_TEST_PEEK` (bytes to watch, also from the play state or Link), `TRIAEVUM_VR_TEST_FILESELECT` and `TRIAEVUM_VR_TEST_PAUSE` (clicks in our own menus).

## Physical QA and remaining project work

- **CE first.** Use an isolated test slot or copied save. Verify a standard file and old randomized file, then create new Normal and MQ seeds. Test presets, codes, exclusion edits, grant count and exhaustion, time, wallet upgrades, consumption, Hero Mode, damage stacking and fairy revival. Save, reload and copy. Verify seed, tracker and acquired items. Test keyboard/controller navigation, both hands and readability.
- **World safety.** Play through both fixed layouts with representative combined settings. Include early adult return with loot, warp songs, exhaustion of keys, death, savewarps, shops and room-clear enemies. Record the seed, code, layout, generator version, last check and reproduction route for failures. The world rules cover routes, not collision, cutscenes or combat.
- **Great Fairy.** Check all six Lullaby appearances, three spells and three upgrades. The head turns down by up to eight degrees near the end of her turn in first-person VR. Check child/adult access where possible, repeat visits, eye contact, both eyes and unmodified cinema behaviour.
- **Ganondorf.** Gameplay → World → Ganondorf's blood defaults to green with optional red. Check the actual defeat cough, other effects, persistence after restart and PC parity. Local frame tests do not establish the final appearance in-headset.
- **Performance and PC parity.** Verify the actual PC launcher loads the intended build and content, including Market changes. Measure first-entry and warmed frame times on Quest 3 at 120 Hz, especially Market and Kakariko. Track missed frames against the 16.67 ms game-frame budget at 60 fps and 8.33 ms display interval. Check first-launch preparation with the completed playthrough cache and a clean PC/Quest profile. A locked rate and complete shader coverage remain unverified.
