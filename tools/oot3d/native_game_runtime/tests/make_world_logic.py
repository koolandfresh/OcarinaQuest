"""Compile OoT Randomizer 9.1's world rules into oot3d_vr_randomizer_logic.h.

    python make_world_logic.py path/to/ootr-reference [output]

The folder needs LocationList.py, reference-9.1/ItemList.py and
reference-9.1/data from the v9.1 tag. Settings stay adjustable in the table, so
a new option needs a value and no new rules. Tricks stay adjustable too.
Glitches and the techniques of advanced logic are compiled out.
"""
import ast
import importlib.util
import json
import pathlib
import re
import sys

sys.dont_write_bytecode = True
here = pathlib.Path(__file__).resolve().parent
audit = pathlib.Path(sys.argv[1])
target = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else here.parent / "oot3d_vr_randomizer_logic.h"

# What the game does with none of the randomizer's options. A setting which is
# not listed is a switch and off. These are the values that the rules compare.
NATIVE = {
    "starting_age": "child", "open_forest": "closed", "open_kakariko": "closed",
    # The altar wants the three stones, the Ocarina of Time and its song.
    "open_door_of_time": "stones_oot_sot", "zora_fountain": "closed", "gerudo_fortress": "normal",
    "bridge": "vanilla", "lacs_condition": "vanilla", "shuffle_ganon_bosskey": "vanilla",
    "scarecrow_behavior": "vanilla", "damage_multiplier": "normal", "deadly_bonks": "none",
    "shuffle_pots": "off", "shuffle_scrubs": "off", "shuffle_tcgkeys": "vanilla", "hints": "always",
    "shuffle_gerudo_fortress_heart_piece": "vanilla", "shuffle_interior_entrances": "off",
    "skip_reward_from_rauru": "not_free", "selected_adult_trade_item": "none",
    "chicken_count": 7, "big_poe_count": 10,
    "bridge_stones": 3, "bridge_medallions": 6, "bridge_rewards": 9, "bridge_tokens": 100, "bridge_hearts": 20,
    "lacs_stones": 3, "lacs_medallions": 6, "lacs_rewards": 9, "lacs_tokens": 100, "lacs_hearts": 20,
    "ganon_bosskey_stones": 3, "ganon_bosskey_medallions": 6, "ganon_bosskey_rewards": 9,
    "ganon_bosskey_tokens": 100, "ganon_bosskey_hearts": 20, "triforce_goal_per_world": 20,
}
SWITCHES = {
    "adult_trade_shuffle", "blue_fire_arrows", "complete_mask_quest", "disable_trade_revert", "entrance_shuffle",
    "fix_broken_drops", "free_bombchu_drops", "keysanity", "plant_beans", "shuffle_dungeon_entrances",
    "shuffle_empty_pots", "shuffle_expensive_merchants", "shuffle_hideout_entrances",
    "shuffle_individual_ocarina_notes", "shuffle_overworld_entrances", "shuffle_silver_rupees",
    "skip_child_zelda", "warp_songs", "logic_no_night_tokens_without_suns_song",
    # This port's own setting: every small key is where the game has it, so LOCKS applies.
    "keys_in_place",
}
DUNGEONS = ("Deku Tree", "Dodongos Cavern", "Jabu Jabus Belly", "Bottom of the Well", "Ice Cavern",
            "Gerudo Training Ground", "Forest Temple", "Fire Temple", "Water Temple", "Spirit Temple",
            "Shadow Temple", "Ganons Castle")
# Hints hold nothing.
UNUSED = {"HintStone", "Hint"}
# The Gossip Stones by the last byte of their message's number. Nine share one
# number and go by the number of the grotto which they stand in.
STONES = [(i + 1, 0, n + " Gossip Stone" + (" (" + w + ")" if w else "")) for i, (n, _, w) in enumerate(s.partition(":") for s in (
    "ZF Fairy", "ZF Jabu", "LH Lab", "DMT", "DMC", "ToT:Left", "ToT:Left-Center", "LH:Southwest", "ZD", "Graveyard",
    "HC Rock Wall", "ZR Near Domain", "ZR Near Grottos", "ToT:Right-Center", "LH:Southeast", "ToT:Right", "GV", "HC Malon",
    "HF Cow Grotto", "Dodongos Cavern", "GC Maze", "SFM Maze:Lower", "SFM Maze:Upper", "", "GC Medigoron", "Colossus",
    "HC Storms Grotto", "SFM Saria", "LW", "KF", "KF Deku Tree:Left", "KF Deku Tree:Right")) if n] + [
    (24, hole, n + " Grotto Gossip Stone") for hole, n in (
        (0, "HF Near Market"), (2, "HF Southeast"), (3, "HF Open"), (8, "Kak Open"), (9, "ZR Open"), (12, "KF Storms"),
        (20, "LW Near Shortcuts"), (23, "DMT Storms"), (26, "DMC Upper"))]
# Things in rooms. A few are not there on the 3DS: the registry leaves them out.
THINGS = {"SilverRupee", "Pot", "FlyingPot", "Crate", "SmallCrate", "Beehive", "Wonderitem", "RupeeTower", "Freestanding"}
# The buttons each song needs, for shuffled ocarina buttons.
SONGS = {
    "Zeldas_Lullaby": "<^>", "Eponas_Song": "^<>", "Sarias_Song": "v><", "Suns_Song": ">v^", "Song_of_Time": ">Av",
    "Song_of_Storms": "Av^", "Minuet_of_Forest": "A^<>", "Bolero_of_Fire": "vA>", "Serenade_of_Water": "Av><",
    "Nocturne_of_Shadow": "<>Av", "Requiem_of_Spirit": "Av>", "Prelude_of_Light": "^><",
    # The whole set, as the longest frog song changes with the seed.
    "ZR_Frogs_Ocarina_Game": "A<^v>",
}
BUTTONS = {"A": "Ocarina_A_Button", "<": "Ocarina_C_left_Button", "^": "Ocarina_C_up_Button",
           "v": "Ocarina_C_down_Button", ">": "Ocarina_C_right_Button"}

# The reference's key counts let Link waste keys on any door, as if he might
# already own everything. With the game's own layout the item which some doors
# need lies behind the others, and these four temples cannot pass that test. For
# them each locked door is also listed by its switch flag in the scene: where Link
# can stand at it, with no more than he needs for that, and which door each of the
# reference's key rules means. An inner list is a set of doors, and any set will
# do. True is a count which only guards against the other age's use of a key.
LOCKS = {
    (0, "Water Temple"): ("Small_Key_Water_Temple", {
        6: ("Water Temple Lobby", "True"),                   # the central pillar's ground floor
        21: ("Water Temple Lobby", "True"),                  # to the middle water level
        5: ("Water Temple Lobby", "True"),
        2: ("Water Temple Falling Platform Room", "True"),
        1: ("Water Temple Dive", "Longshot or Hover_Boots"),
        9: ("Water Temple North Basement", "True"),
    }, {
        "Water Temple Falling Platform Room": [[5]], "Water Temple North Basement": [[1]],
        "Water Temple Middle Water Level": [[21]], "Water Temple GS Central Pillar": [[6]],
        "Water Temple Central Pillar Chest": [[6]], "Water Temple Boss Key Chest Room": [[9]],
        "Water Temple Dark Link Region": [[2]],
    }),
    (0, "Spirit Temple"): ("Small_Key_Spirit_Temple", {
        30: ("Child Spirit Before Locked Door", "True"),
        21: ("Spirit Temple Central Chamber", "True"),       # to the Silver Gauntlets
        13: ("Early Adult Spirit Temple", "True"),
        27: ("Adult Spirit Temple Climb", "True"),
        28: ("Spirit Temple Anubis Room", "True"),
    }, {
        "Child Spirit Temple Climb": [[30]], "Child Spirit Before Locked Door": [[30]],
        "Spirit Temple Central Chamber": [[13]], "Adult Spirit Temple Climb": [[13]],
        "Early Adult Spirit Temple": [[13]], "Spirit Temple Anubis Room": [[27]],
        "Spirit Temple Big Mirror Room": [[28]], "Desert Colossus Hands": [[21]],
        "Spirit Temple Silver Gauntlets Chest": [[21]],
        "Spirit Temple Child Climb North Chest": True, "Spirit Temple Child Climb East Chest": True,
        "Spirit Temple GS Sun on Floor Room": True, "Spirit Temple Map Chest": True,
        "Spirit Temple Sun Block Room Chest": True, "Spirit Temple GS Lobby": True,
        "Spirit Temple GS Hall After Sun Block Room": True,
        "Spirit Temple Sun Block Room Silver Rupee Left": True,
        "Spirit Temple Sun Block Room Silver Rupee Center Front": True,
        "Spirit Temple Sun Block Room Silver Rupee Center Back": True,
        "Spirit Temple Sun Block Room Silver Rupee Right Front": True,
        "Spirit Temple Sun Block Room Silver Rupee Right Back": True,
        **{"Spirit Temple " + pot: True for pot in (
            "Central Chamber Pot 1", "Central Chamber Pot 2", "Central Chamber Pot 3", "Central Chamber Pot 4",
            "Central Chamber Flying Pot 1", "Central Chamber Flying Pot 2", "Hall After Sun Block Room Pot 1",
            "Hall After Sun Block Room Pot 2")},
    }),
    (1, "Fire Temple"): ("Small_Key_Fire_Temple", {
        23: ("Fire Temple Lower", "True"),                   # to the Megaton Hammer
        30: ("Fire Temple Big Lava Room", "True"),
        26: ("Fire Temple Upper Lizalfos Maze", "True"),
        24: ("Fire Temple Upper", "True"),
        27: ("Fire Temple Upper", "True"),
    }, {
        "Fire Temple Lower Locked Door": [[23]], "Fire Temple Elevator Room": [[30]],
        "Fire Temple Shoot Torch On Wall Room": [[26]], "Fire Temple MQ GS Above Flame Maze": [[24, 27]],
        "Fire Temple MQ Chest On Fire": [[24], [27]], "Fire Temple MQ Hammer Steps Hookshot Wonderitem": [[24, 27]],
    }),
    (1, "Shadow Temple"): ("Small_Key_Shadow_Temple", {
        25: ("Shadow Temple Beginning", "True"),             # to the Hover Boots
        22: ("Shadow Temple First Beamos", "True"),
        23: ("Shadow Temple Lower Huge Pit", "True"),
        24: ("Shadow Temple Invisible Spikes", "True"),
        21: ("Shadow Temple After Wind", "True"),
        27: ("Shadow Temple Invisible Maze", "True"),
    }, {
        "Shadow Temple Dead Hand Area": [[25]], "Shadow Temple Upper Huge Pit": [[22]],
        "Shadow Temple Invisible Blades Room": True, "Shadow Temple Falling Spikes": True,
        "Shadow Temple Invisible Spikes": [[23]], "Shadow Temple Wind Tunnel": [[24]],
        "Shadow Temple Boat": [[21]], "Shadow Temple After Wind": [[21]],
        "Shadow Temple MQ Spike Walls Left Chest": [[27]], "Shadow Temple MQ Spike Walls Pot": [[27]], "Shadow Temple MQ Boss Key Chest": [[27]],
    }),
}


def module(path):
    spec = importlib.util.spec_from_file_location(path.stem, path)
    result = importlib.util.module_from_spec(spec)
    sys.modules[path.stem] = result
    spec.loader.exec_module(result)
    return result


def read(path):
    text = re.sub(r"#[^\n]*", "", path.read_text(encoding="utf-8"))
    return json.loads(re.sub(r"\s*\n\s*", " ", text))


def escape(name):
    return re.sub(r"['()\[\]-]", "", name.replace(" ", "_"))


reference = audit / "reference-9.1"
item_table = module(reference / "ItemList.py").item_table
location_table = module(audit / "LocationList.py").location_table
helpers = {}
for key, text in read(reference / "data/LogicHelpers.json").items():
    name, _, args = key.rstrip(")").partition("(")
    helpers[name] = ([a.strip() for a in args.split(",")] if args else [], ast.parse(text.strip(), mode="eval").body)

# Item 0 is everything the rules never ask for.
items, item_names = {"": 0}, ["Nothing"]
natives = {escape(n): (n, row) for n, row in item_table.items() if n != "Nothing"}
# What the fill has to tell apart, in the order of ItemKind
KINDS = {"Item": 0, "Map": 1, "Compass": 2, "SmallKey": 3, "HideoutSmallKey": 4, "TCGSmallKey": 5, "BossKey": 6,
         "GanonBossKey": 7, "SilverRupee": 8, "DungeonReward": 9, "Song": 10, "Token": 11, "Shop": 12, "Event": 13, "Drop": 13,
         "Refill": 13, "SmallKeyRing": 3, "HideoutSmallKeyRing": 4, "TCGSmallKeyRing": 5}
SPOTS = {"Event": 0, "Chest": 1, "Collectable": 2, "BossHeart": 3, "NPC": 4, "Song": 5, "Boss": 6, "Cutscene": 7,
         "GS Token": 8, "Shop": 9, "Scrub": 10, "GrottoScrub": 10, "Drop": 11, "MaskShop": 12, "SilverRupee": 13,
         "Pot": 14, "FlyingPot": 14, "Crate": 16, "SmallCrate": 16, "Freestanding": 17, "RupeeTower": 17, "Wonderitem": 18,
         "Beehive": 19}
AREAS = ["ROOT", "HYRULE_FIELD", "LON_LON_RANCH", "MARKET", "TEMPLE_OF_TIME", "CASTLE_GROUNDS", "HYRULE_CASTLE",
         "OUTSIDE_GANONS_CASTLE", "KOKIRI_FOREST", "LOST_WOODS", "SACRED_FOREST_MEADOW", "DEATH_MOUNTAIN_TRAIL",
         "GORON_CITY", "DEATH_MOUNTAIN_CRATER", "ZORA_RIVER", "ZORAS_DOMAIN", "ZORAS_FOUNTAIN", "LAKE_HYLIA",
         "KAKARIKO_VILLAGE", "GRAVEYARD", "GERUDO_VALLEY", "GERUDO_FORTRESS", "THIEVES_HIDEOUT", "HAUNTED_WASTELAND",
         "DESERT_COLOSSUS"]
place_codes = {name: i for i, name in enumerate(location_table)}
# In the order of the registry
SOURCES = ("", "Chest", "Freestanding", "BossHeart", "Gift", "Song", "Reward", "Cutscene", "Token", "Shop", "Scrub", "Mask",
           "Silver", "Pot", "Crate", "Rupee", "Wonder", "Hive")


def item(name):
    name = escape(name)
    if name not in items:
        items[name] = len(item_names)
        item_names.append(natives[name][0] if name in natives else name.replace("_", " "))
    return items[name]


settings = {}
# Every choice of a setting which seeds already have, native first
values = {"damage_multiplier": ["normal", "half", "double", "quadruple", "ohko"]}


def setting(name):
    return settings.setdefault(name, len(settings))


def value(name, text):
    if isinstance(text, (int, bool)):
        return int(text)
    known = values.setdefault(name, ["none"] if name == "selected_adult_trade_item" else [NATIVE[name]])
    if text not in known:
        known.append(text)
    return known.index(text)


nodes, node_ids, args = [], {}, []
arg_ids = {}


def node(op, n=0, a=0):
    assert 0 <= n < 256 and 0 <= a < 65536, (op, n, a)
    key = (op, n, a)
    if key not in node_ids:
        node_ids[key] = len(nodes)
        nodes.append(key)
    return node_ids[key]


def listed(op, children, extra=()):
    key = tuple(extra) + tuple(children)
    if key not in arg_ids:
        arg_ids[key] = len(args)
        args.extend(key)
    return node(op, len(children), arg_ids[key])


FALSE, TRUE = node("False"), node("True")


def both(op, children):
    none, all_ = (TRUE, FALSE) if op == "And" else (FALSE, TRUE)
    flat = []
    for child in children:
        if child == all_:
            return all_
        if child == none:
            continue
        if nodes[child][0] == op:
            start, count = nodes[child][2], nodes[child][1]
            flat += args[start:start + count]
        else:
            flat.append(child)
    flat = list(dict.fromkeys(flat))
    return none if not flat else flat[0] if len(flat) == 1 else listed(op, flat)


def negate(child):
    return TRUE if child == FALSE else FALSE if child == TRUE else node("Not", 0, child)


def only_settings(child):
    op, n, a = nodes[child]
    if op in ("And", "Or"):
        return all(map(only_settings, args[a:a + n]))
    return only_settings(a) if op == "Not" else op in ("Is", "Less", "False", "True")


def on(name):
    if name.startswith(("glitch_", "adv_")):
        return FALSE
    assert name in SWITCHES or name.startswith(("logic_", "shortcuts_", "skipped_trial_")) or name == "night_start", name
    return negate(node("Is", 0, setting(name)))


def has(name, count=1):
    return node("Has", count, item(name))


def threshold(expr):
    """A fixed number, or the value of a setting with the top bit set."""
    if isinstance(expr, ast.Constant):
        return int(expr.value)
    assert expr.id in NATIVE, expr.id
    return 0x8000 | setting(expr.id)


AREA_TEXT = {"ROOT": "Link's Pocket", "TEMPLE_OF_TIME": "Temple of Time", "CASTLE_GROUNDS": "Castle Grounds",
             "OUTSIDE_GANONS_CASTLE": "Outside Ganon's Castle", "ZORA_RIVER": "Zora's River", "ZORAS_DOMAIN": "Zora's Domain",
             "ZORAS_FOUNTAIN": "Zora's Fountain", "GERUDO_FORTRESS": "Gerudo's Fortress", "THIEVES_HIDEOUT": "Thieves' Hideout"}
DUNGEON_TEXT = {"Dodongos Cavern": "Dodongo's Cavern", "Jabu Jabus Belly": "Jabu Jabu's Belly", "Ganons Castle": "Ganon's Castle"}


class Compiler:
    """One quest's regions. at() and here() become events of their region."""

    def __init__(self, quest):
        self.quest, self.region, self.kind, self.spot = quest, None, None, None
        temples = [(name, *row) for (mq, name), row in LOCKS.items() if mq == quest]
        self.locks = [(key, flag, *at) for _, key, doors, _ in temples for flag, at in doors.items()]
        self.uses = {key: uses for _, key, _, uses in temples}
        assert len(self.locks) <= 32
        self.sub, self.pending = {}, []
        self.wanted, self.given = set(), set()

    def compile(self, text, region, kind=None, spot=None):
        self.region, self.kind, self.spot = region, kind, spot
        return self.visit(ast.parse(text.strip(), mode="eval").body, {})

    def visit(self, e, env):
        return getattr(self, "on_" + type(e).__name__)(e, env)

    def on_Constant(self, e, env):
        if isinstance(e.value, str):
            self.wanted.add(escape(e.value))
            return has(e.value)
        assert isinstance(e.value, bool), e.value
        return TRUE if e.value else FALSE

    def on_BoolOp(self, e, env):
        return both("And" if isinstance(e.op, ast.And) else "Or", [self.visit(v, env) for v in e.values])

    def on_UnaryOp(self, e, env):
        assert isinstance(e.op, ast.Not)
        child = self.visit(e.operand, env)
        # Everything else only grows, which the search relies on.
        assert only_settings(child), ast.dump(e)
        return negate(child)

    def on_Tuple(self, e, env):
        name, count = e.elts
        name = env.get(name.id, name) if isinstance(name, ast.Name) else name
        name = name.id if isinstance(name, ast.Name) else name.value
        self.wanted.add(escape(name))
        count = threshold(count)
        if name in self.uses:
            doors = self.uses[name][self.spot]
            bits = {flag: i for i, (key, flag, *_) in enumerate(self.locks) if key == name}
            way = TRUE if doors is True else both("Or", [
                both("And", [node("Door", bits[flag]) for flag in together]) for together in doors])
            return both("Or", [both("And", [on("keys_in_place"), way]),
                               both("And", [negate(on("keys_in_place")), has(name, count)])])
        return has(name, count) if count < 0x8000 else node("HasSetting", count & 0x7fff, item(name))

    def on_Subscript(self, e, env):
        assert e.value.id == "skipped_trials"
        return on("skipped_trial_" + e.slice.id)

    def on_Compare(self, e, env):
        assert len(e.ops) == 1
        left, right, op = e.left, e.comparators[0], type(e.ops[0])
        left = env.get(left.id, left) if isinstance(left, ast.Name) else left
        right = env.get(right.id, right) if isinstance(right, ast.Name) else right
        if op is ast.In:
            assert right.id == "dungeon_shortcuts" and left.value in DUNGEONS
            return on("shortcuts_" + escape(left.value))
        assert isinstance(left, ast.Name)
        if left.id == "age":
            assert op is ast.Eq
            if isinstance(right, ast.Name):
                assert right.id == "starting_age"
                return both("Or", [both("And", [node("Adult" if a == "adult" else "Child"),
                                                node("Is", value("starting_age", a), setting("starting_age"))])
                                   for a in ("child", "adult")])
            return node({"child": "Child", "adult": "Adult"}[right.value])
        if isinstance(right, ast.Name):
            # A helper asking which item or age it was called with
            assert op is ast.Eq and left.id not in NATIVE and right.id not in NATIVE
            return TRUE if left.id == right.id else FALSE
        if left.id in SWITCHES:
            # The reference compares this switch with a word, which is never true.
            assert (left.id, right.value, op) == ("shuffle_overworld_entrances", "off", ast.Eq)
            return FALSE
        assert left.id in NATIVE, left.id
        if op is ast.Lt:
            return node("Less", right.value, setting(left.id))
        result = node("Is", value(left.id, right.value), setting(left.id))
        return result if op is ast.Eq else negate(result)

    def on_Name(self, e, env):
        name = e.id
        if name in env:
            return self.visit(env[name], {})
        if name in ("at_day", "at_night", "at_dampe_time"):
            if name == "at_night" and self.kind == "GS Token":
                plain = node("Night")
                strict = on("logic_no_night_tokens_without_suns_song")
                song = self.visit(ast.parse("can_play(Suns_Song)", mode="eval").body, {})
                return both("Or", [both("And", [strict, song]), both("And", [negate(strict), plain])])
            return node({"at_day": "Day", "at_night": "Night", "at_dampe_time": "Dampe"}[name])
        if name in helpers:
            assert not helpers[name][0], name
            return self.visit(helpers[name][1], {})
        if name in natives:
            return has(name)
        if name == "had_night_start":
            return on("night_start")
        if name == "has_bottle":
            bottles = [has(n) for n, (_, row) in natives.items() if (row[3] or {}).get("bottle")]
            return both("Or", bottles + [has("Rutos_Letter", 2)])
        if name in NATIVE:
            assert name == "shuffle_interior_entrances", name
            return negate(node("Is", value(name, "off"), setting(name)))
        if name[0].isupper():
            self.wanted.add(name)
            return has(name)
        return on(name)

    def on_Call(self, e, env):
        name = e.func.id
        given = [env.get(a.id, a) if isinstance(a, ast.Name) else a for a in e.args]
        if name in ("at", "here"):
            region = given[0].value if name == "at" else self.region
            return self.remote(region, given[-1], env)
        if name in helpers:
            names, body = helpers[name]
            assert len(names) == len(given), name
            return self.visit(body, dict(zip(names, given)))
        if name == "has_soul":
            return TRUE
        if name == "region_has_shortcuts":
            assert given[0].value == "King Dodongo Boss Room"
            return on("shortcuts_Dodongos_Cavern")
        if name == "has_all_notes_for_song":
            song = given[0].id if isinstance(given[0], ast.Name) else escape(given[0].value)
            if song == "Scarecrow_Song":
                free = node("Is", value("scarecrow_behavior", "free"), setting("scarecrow_behavior"))
                return both("Or", [free, listed("Count", [has(b) for b in BUTTONS.values()], [2])])
            return both("And", [has(BUTTONS[b]) for b in SONGS[song]])
        if name == "has_hearts":
            return node("Hearts", 0, threshold(given[0]))
        counted = {"has_stones": ("stone",), "has_medallions": ("medallion",),
                   "has_dungeon_rewards": ("stone", "medallion")}
        if name in counted:
            kinds = counted[name]
            which = [has(n) for n, (_, row) in natives.items() if any((row[3] or {}).get(k) for k in kinds)]
            return listed("Count", which, [threshold(given[0])])
        assert name == "can_live_dmg", name
        hearts = given[0].value
        revive, spell = (len(given) <= i or given[i].value for i in (1, 2))
        safe = [node("Is", value("damage_multiplier", k), setting("damage_multiplier"))
                for k, limit in (("quadruple", .75), ("double", 1.5), ("normal", 3), ("half", 6)) if hearts < limit]
        if revive:
            safe.append(self.visit(ast.parse("Fairy", mode="eval").body, {}))
        if spell:
            safe.append(self.visit(ast.parse("Nayrus_Love and Magic_Meter", mode="eval").body, {}))
        return both("Or", safe)

    def remote(self, region, expr, env):
        """Something which has to be done in another region, or here at either age."""
        key = region, ast.dump(expr), tuple(sorted((k, ast.dump(v)) for k, v in env.items()))
        if key not in self.sub:
            kept = self.region, self.kind
            self.region, self.kind = region, "Event"
            # Reserve the name first: a rule may lead back to itself.
            name = "%s%s rule %d" % ("MQ " if self.quest else "", region, 1 + sum(k[0] == region for k in self.sub))
            self.sub[key] = name
            self.pending.append((region, name, self.visit(expr, env)))
            self.region, self.kind = kept
        return has(self.sub[key])


registry = {}
for source, bank, scene, flag, name in re.findall(
        r'\{(\w+)Source, (\w+), (\d+), (\d+), "([^"]+)"\}',
        (here.parent / "oot3d_vr_randomizer_locations.h").read_text(encoding="utf-8")):
    kind = SOURCES.index(source)
    registry[name] = kind << 24 | {"Both": 0, "NormalQuest": 1, "MasterQuest": 2}[bank] << 16 | int(scene) << 8 | int(flag)

SHOP = {
    "Buy Fish": "Progressive_Wallet", "Buy Goron Tunic": "Progressive_Wallet and is_adult",
    "Buy Bombchu (20)": "Progressive_Wallet", "Buy Bombs (30)": "Progressive_Wallet",
    "Buy Zora Tunic": "(Progressive_Wallet, 2) and is_adult", "Buy Blue Fire": "(Progressive_Wallet, 2)",
}
BOTTLED = {"Buy Blue Fire", "Buy Blue Potion", "Buy Bottle Bug", "Buy Fish", "Buy Green Potion", "Buy Poe",
           "Buy Red Potion for 30 Rupees", "Buy Red Potion for 40 Rupees", "Buy Red Potion for 50 Rupees",
           "Buy Fairy's Spirit"}


def build(mq):
    """Regions with their exits and locations, each with its rule."""
    files = ["Overworld", "Bosses"] + [d + (" MQ" if mq else "") for d in DUNGEONS]
    regions = [r for f in files for r in read(reference / "data/World" / (f + ".json"))]
    index = {r["region_name"]: i for i, r in enumerate(regions)}
    assert len(index) == len(regions)
    compiler, rows, skipped = Compiler(mq), [], set()
    for r in regions:
        name, exits, places = r["region_name"], [], []
        for to, rule in r.get("exits", {}).items():
            exits.append((index[to], compiler.compile(rule, name, spot=to)))
        if "savewarp" in r:
            exits.append((index[r["savewarp"].split(" -> ")[1]], TRUE))
        for place, rule in r.get("locations", {}).items():
            kind, _, _, _, holds, _ = location_table[place]
            if kind in UNUSED:
                assert not holds or kind in ("HintStone", "Hint") or escape(holds) not in natives \
                    or natives[escape(holds)][1][1] is not True, place
                skipped.add(kind)
                continue
            if kind in THINGS:
                if place not in registry:
                    # A silver rupee would be missed. None is missing.
                    assert kind != "SilverRupee", place
                    continue
                assert kind == "SilverRupee" or not holds or escape(holds) not in natives \
                    or natives[escape(holds)][1][1] is not True, place
            rule = compiler.compile(rule, name, kind, place)
            known = escape(holds) in natives if holds else False
            places.append((place, rule, item(holds) if known else 0, registry.get(place, 0),
                           SPOTS[kind] + (kind == "Pot" and r.get("is_boss_room", False)), place_codes[place]))
        for event, rule in r.get("events", {}).items():
            compiler.given.add(escape(event))
            places.append((event, compiler.compile(rule, name, spot=event), item(event), 1, 0, 0))
        time = 3 if r.get("time_passes") else {"DAY": 1, "DAMPE": 2, "ALL": 3, None: 0}[r.get("provides_time")]
        area = AREAS.index(r["hint"]) + 1 if "hint" in r else 0
        if "dungeon" in r:
            area = len(AREAS) + 1 + DUNGEONS.index(r["dungeon"])
        rows.append([name, time, exits, places, area])
    for region, event, rule in compiler.pending:
        rows[index[region]][3].append((event, rule, item(event), 1, 0, 0))
        compiler.given.add(escape(event))
    locks = [(item(key), flag, index[region], compiler.compile(rule, region)) for key, flag, region, rule in compiler.locks]
    missing = {w for w in compiler.wanted if w not in natives and w not in compiler.given}
    assert not missing, missing
    # Last, so that they change no other number. What is done on the way stays done.
    rules = {p: (i, rule) for i, r in enumerate(regions) for p, rule in r.get("locations", {}).items()
             if location_table[p][0] == "HintStone"}
    assert set(rules) == {name for _, _, name in STONES}, set(rules) ^ {name for _, _, name in STONES}
    stones = [(number, hole, name, compiler.compile(re.sub(r"^here\((.*)\)$", r"\1", rules[name][1]), rows[rules[name][0]][0]), rules[name][0])
              for number, hole, name in STONES]
    print("%s: %d regions, %d exits, %d locations and events" % (
        "Master Quest" if mq else "Normal", len(rows), sum(len(r[2]) for r in rows), sum(len(r[3]) for r in rows)))
    return rows, locks, stones


worlds, locks, stones = zip(*(build(False), build(True)))
suns_song = Compiler(False).compile("can_play(Suns_Song)", "Root")
# What Link needs to buy each of the shops' goods, wherever they are sold
WARES = []
for key, (name, (kind, _, row, extra)) in natives.items():
    if kind == "Shop" and name != "Sold Out":
        rule = SHOP.get(name, "True") + (" and has_bottle" if name in BOTTLED else "")
        if name.startswith("Buy Bombchu ("):
            rule += " and found_bombchus"
        WARES.append((key, Compiler(False).compile(rule, "Root"), extra["price"], row))
listed_checks = {p[3] for rows in worlds for r in rows for p in r[3]} - {0, 1}
assert listed_checks == set(registry.values()), set(registry) - {
    p[0] for rows in worlds for r in rows for p in r[3]}
for name, (alias, count) in ((n, row[3]["alias"]) for n, (_, row) in natives.items() if (row[3] or {}).get("alias")):
    if name in items:
        item(alias)
# Every other item too, so that a place can hold any of them
for name in natives:
    item(name)
for name, (alias, count) in ((n, row[3]["alias"]) for n, (_, row) in natives.items() if (row[3] or {}).get("alias")):
    item(alias)

names, name_ids = [], {}


def text(s):
    if s not in name_ids:
        name_ids[s] = len(names)
        names.append(s)
    return name_ids[s]


def table(kind, name, rows, per_line=12):
    lines = [", ".join(rows[i:i + per_line]) for i in range(0, len(rows), per_line)]
    return "inline constexpr %s %s[] = {\n    %s\n};\n" % (kind, name, ",\n    ".join(lines))


out = ["""// Generated by tests/make_world_logic.py. Do not edit.
// World rules of the OoT Randomizer, version 9.1, used under the MIT licence:
//
""" + "".join(("// " + line).rstrip() + "\n" for line in (reference / "LICENSE").read_text(encoding="utf-8").splitlines())
       + """#pragma once
#include <cstdint>

namespace Oot3dA32Window::Randomizer::Logic {

// One step of a rule. And, Or and Count read N entries of Args from A. Count has
// its threshold first. A threshold with the top bit set is a setting's value.
enum Op : uint8_t { False, True, Has, HasSetting, And, Or, Not, Is, Less, Child, Adult, Day, Night, Dampe, Count, Hearts, Door };
struct Node { Op Kind; uint8_t N; uint16_t A; };
// Area is where the region lies, or 0 to ask its neighbours. See AreaNames.
struct Region { uint16_t Name; uint8_t Time, Area; uint16_t Exit, Place; };
struct Exit { uint16_t To, Rule; };
// Check is the location registry's ID, 1 for something which Link does rather
// than collects, and 0 for a named location without an ID. Code is its place in
// the reference's own list.
struct Place { uint16_t Name, Rule, Holds, Region; uint32_t Check; uint16_t Code; uint8_t Kind; };
enum PlaceKind : uint8_t {
    EventPlace, ChestPlace, FreestandingPlace, HeartPlace, GiftPlace, SongPlace, RewardPlace, ScenePlace, TokenPlace, ShopPlace,
    ScrubPlace, DropPlace, MaskPlace, SilverPlace, PotPlace, BossPotPlace, CratePlace, RupeePlace, WonderPlace, HivePlace
};
enum ItemKind : uint8_t {
    PlainItem, MapItem, CompassItem, SmallKeyItem, HideoutKeyItem, GameKeyItem, BossKeyItem, GanonKeyItem, SilverItem, RewardItem,
    SongItem, TokenItem, ShopItem, EventItem
};
// Advances can open a route. Priority goes before the rest. Junk is a weight, or
// -1 for what is no junk. Code is the reference's own place for it. Home is the
// area which a dungeon's item belongs to.
struct ItemInfo { uint16_t Code; ItemKind Kind; uint8_t Home; bool Advances, Priority, Bottle; int8_t Junk; };
// One of the shops' goods: the rule to buy it, its price and its row in the game's
// list of them
struct Ware { uint16_t Item, Rule, Price; uint8_t Row; };
// A locked door: its key, its switch flag, and where Link can stand at it.
struct Lock { uint16_t Key, Flag, Region, Rule; };
// A Gossip Stone: the last byte of its message's number, and the grotto where several
// share one.
struct Stone { uint8_t Text, Grotto; uint16_t Name, Rule, Region; };
constexpr unsigned StoneCount = 40;
struct Map {
    const Region* Regions; const Exit* Exits; const Place* Places; const Lock* Locks; const Stone* Stones;
    unsigned RegionCount, ExitCount, PlaceCount, LockCount;
};
"""]
order = sorted(settings, key=settings.get)
out.append("enum Setting : uint16_t {\n    %s,\n    SettingCount\n};\n" % ",\n    ".join(order))
named = [(s, v) for s in order for v in values.get(s, [])]
out.append("// The values which rules compare. The first is the unmodified game's.\nnamespace Value {\nenum : uint16_t {\n    %s\n};\n}\n" % ",\n    ".join(
    "%s_%s = %d" % (s, escape(v).lower(), values[s].index(v)) for s, v in named))
out.append(table("uint16_t", "NativeSettings",
                 [str(NATIVE[s] if isinstance(NATIVE.get(s), int) else 0) for s in order], 24))
used = sorted((i, n) for n, i in items.items() if n in natives)
out.append("namespace Item {\nenum : uint16_t {\n    None,\n    %s,\n    Count_ = %d\n};\n}\n" % (
    ",\n    ".join("%s = %d" % (n, i) for i, n in used), len(item_names)))
out.append("// Items which also count as another one.\nstruct Alias { uint16_t Item, As, Count; };\n" + table(
    "Alias", "Aliases", ["{%d, %d, %d}" % (items[n], items[escape(row[3]["alias"][0])], row[3]["alias"][1])
                         for n, (_, row) in natives.items() if n in items and (row[3] or {}).get("alias")], 8))
out.append(table("Node", "Nodes", ["{%s,%d,%d}" % n for n in nodes], 10))
out.append(table("uint16_t", "Args", list(map(str, args)), 24))
tables = []
for mq, rows in enumerate(worlds):
    regions, exits, places = [], [], []
    for i, (name, time, outward, holding, area) in enumerate(rows):
        regions.append("{%d,%d,%d,%d,%d}" % (text(name), time, area, len(exits), len(places)))
        exits += ["{%d,%d}" % e for e in outward]
        places += ["{%d,%d,%d,%d,0x%x,%d,%d}" % (text(p), rule, holds, i, check, code, kind)
                   for p, rule, holds, check, kind, code in holding]
    regions.append("{0,0,0,%d,%d}" % (len(exits), len(places)))
    q = "Mq" if mq else "Normal"
    tables += [table("Region", q + "Regions", regions, 8), table("Exit", q + "Exits", exits, 12),
               table("Place", q + "Places", places, 6),
               table("Lock", q + "Locks", ["{%d,%d,%d,%d}" % lock for lock in locks[mq]], 8),
               table("Stone", q + "Stones", ["{%d,%d,%d,%d,%d}" % (n, hole, text(name), rule, region)
                                            for n, hole, name, rule, region in stones[mq]], 8),
               "inline constexpr Map %sMap{%sRegions, %sExits, %sPlaces, %sLocks, %sStones, %d, %d, %d, %d};\n" % (
                   q, q, q, q, q, q, len(rows), len(exits), len(places), len(locks[mq]))]
out += tables
item_text = [text(n) for n in item_names]
codes = {escape(n): i for i, n in enumerate(item_table)}


HOMES = {d: len(AREAS) + 1 + i for i, d in enumerate(DUNGEONS)}
HOMES.update({"Thieves Hideout": AREAS.index("THIEVES_HIDEOUT") + 1, "Treasure Chest Game": AREAS.index("MARKET") + 1})
REWARDS = {reward: HOMES[d] for reward, d in (
    ("Kokiri Emerald", "Deku Tree"), ("Goron Ruby", "Dodongos Cavern"), ("Zora Sapphire", "Jabu Jabus Belly"),
    ("Forest Medallion", "Forest Temple"), ("Fire Medallion", "Fire Temple"), ("Water Medallion", "Water Temple"),
    ("Shadow Medallion", "Shadow Temple"), ("Spirit Medallion", "Spirit Temple"))}
REWARDS["Light Medallion"] = AREAS.index("TEMPLE_OF_TIME") + 1


def info(name):
    key = escape(name)
    if key not in natives:
        return "{0xffff,EventItem,0,0,0,0,-1}"
    kind, advances, _, extra = natives[key][1]
    extra = extra or {}
    place = re.search(r"\((.+?)\)$", name)
    home = REWARDS.get(name, HOMES.get(place.group(1), 0) if place else 0)
    if kind == "SilverRupee":
        home = next(HOMES[d] for d in DUNGEONS if d in name)
    return "{%d,ItemKind(%d),%d,%d,%d,%d,%d}" % (codes[key], KINDS[kind], home, advances is True, advances is False,
                                                 bool(extra.get("bottle")), extra["junk"] if extra.get("junk", -1) >= 0 else -1)


out.append(table("ItemInfo", "Items", [info(n) for n in item_names], 6))
out.append(table("Ware", "Wares", ["{%d,%d,%d,0x%x}" % (items[key], rule, price, row) for key, rule, price, row in WARES], 8))
out.append("inline constexpr const char* AreaNames[] = {\n    \"\", %s\n};\nconstexpr unsigned FirstDungeon = %d;\n" % (
    ", ".join('"%s"' % n for n in [AREA_TEXT.get(a, a.replace("_", " ").title()) for a in AREAS] + [DUNGEON_TEXT.get(d, d) for d in DUNGEONS]),
    len(AREAS) + 1))
out.append("inline constexpr const char* SettingNames[] = {\n    %s\n};\n" % ",\n    ".join('"%s"' % n for n in order))
out.append(table("uint16_t", "ItemNames", list(map(str, item_text)), 24))
out.append("inline constexpr const char* Names[] = {\n    %s\n};\n" % ",\n    ".join(json.dumps(n) for n in names))
out.append("""// Link can choose the time of day.
constexpr uint16_t SunsSong = %d;
constexpr unsigned MaxRegions = %d, MaxExits = %d, MaxPlaces = %d;

} // namespace Oot3dA32Window::Randomizer::Logic
""" % ((suns_song,) + tuple(max(f(w) for w in worlds) for f in (len, lambda w: sum(len(r[2]) for r in w), lambda w: sum(len(r[3]) for r in w)))))
target.write_text("\n".join(out), encoding="utf-8", newline="\n")
print("%d rule nodes, %d arguments, %d items and events, %d settings, %d names, %d bytes" % (
    len(nodes), len(args), len(item_names), len(order), len(names), target.stat().st_size))
