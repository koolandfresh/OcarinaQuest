"""Compare the world solver with the reference's own code on random worlds.

    python check_world_logic.py path/to/ootr-reference world-test [worlds] [seed]

The reference parses its rule files and searches them itself. Settings, tricks,
starting items, what each place holds and some exits are drawn at random for
both. Also fails if oot3d_vr_randomizer_logic.h is out of date.
"""
import concurrent.futures
import contextlib
import io
import pathlib
import random
import re
import subprocess
import sys
import tempfile
import types

sys.dont_write_bytecode = True
here = pathlib.Path(__file__).resolve().parent


def generator(audit):
    """Run the generator into a scratch file, for its numbering and that file."""
    with tempfile.TemporaryDirectory() as folder:
        fresh = pathlib.Path(folder) / "logic.h"
        scope = {"__name__": "generator", "__file__": str(here / "make_world_logic.py")}
        kept, sys.argv = sys.argv, ["", str(audit), str(fresh)]
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                exec(compile((here / "make_world_logic.py").read_text(encoding="utf-8"), "make_world_logic.py", "exec"), scope)
        finally:
            sys.argv = kept
        return scope, fresh.read_bytes()


def reference(audit, g):
    """The reference's modules, with the small parts which it was not given."""
    root = audit / "reference-9.1"
    common = types.ModuleType("RulesCommon")
    common.allowed_globals, common.AccessRule, common.escape_name = {}, object, g["escape"]
    tools = types.ModuleType("Utils")
    tools.data_path = lambda *p: str(root.joinpath("data", *p))
    tools.read_logic_file = lambda p: g["read"](pathlib.Path(p))
    hints = types.ModuleType("HintList")
    hints.misc_item_hint_table, hints.misc_location_hint_table = {}, {}
    sys.modules.update(RulesCommon=common, Utils=tools, HintList=hints)
    sys.path[:0] = [str(root), str(audit)]
    import ast
    if not hasattr(ast, "Index"):
        ast.Index = lambda value: value
    import Entrance, Item, Location, Region, RuleParser, Search, State
    return types.SimpleNamespace(**{m.__name__: m for m in (Entrance, Item, Location, Region, RuleParser, Search, State)})


WORLD_ATTRIBUTES = {"keysanity", "entrance_shuffle", "disable_trade_revert", "skip_child_zelda",
                    "selected_adult_trade_item", "shuffle_silver_rupees"}


class World:
    """As much of the reference's World as its parser and search use."""

    def __init__(self, r, g, mq, settings):
        known = dict(settings)
        shortcuts = [d for d in g["DUNGEONS"] if known.pop("shortcuts_" + g["escape"](d), False)]
        self.skipped_trials = {t: known.pop("skipped_trial_" + t, False)
                               for t in ("Spirit", "Light", "Fire", "Shadow", "Water", "Forest")}
        known["starting_tod"] = "midnight" if known.pop("night_start") else "noon"
        known["dungeon_shortcuts"], known["triforce_hunt"] = shortcuts, False
        # Glitches and advanced techniques are always off
        texts = "".join(p.read_text(encoding="utf-8") for p in (g["reference"] / "data").rglob("*.json"))
        for name in set(re.findall(r"\b(?:logic|glitch|adv)_\w+", texts)):
            known.setdefault(name, False)
        self.settings = types.SimpleNamespace(settings_dict=known, **known)
        for name in WORLD_ATTRIBUTES:
            setattr(self, name, known[name])
        self.shuffle_interior_entrances = known["shuffle_interior_entrances"] != "off"
        self.ensure_tod_access, self.id, self.event_items = True, 0, set()
        self.song_notes = {}
        self.regions, self.names = [], {}
        self.parser = r.RuleParser.Rule_AST_Transformer(self)
        for song, notes in g["SONGS"].items():
            plain = next((n for n in r.Item.ItemInfo.items if g["escape"](n) == song), song.replace("_", " "))
            self.song_notes[plain] = self.song_notes[song.replace("_", " ")] = notes
        self.places = []
        self.shelves = []
        files = ["Overworld", "Bosses"] + [d + (" MQ" if mq else "") for d in g["DUNGEONS"]]
        for row in (x for f in files for x in g["read"](g["reference"] / "data/World" / (f + ".json"))):
            region = r.Region.Region(self, row["region_name"])
            region.provides_time = (3 if row.get("time_passes") else
                                    getattr(r.Region.TimeOfDay, row.get("provides_time", "NONE")))
            self.regions.append(region)
            self.names[region.name] = region
            for name, rule in row.get("exits", {}).items():
                self.leave(r, region, name, rule)
            if "savewarp" in row:
                self.leave(r, region, row["savewarp"].split(" -> ")[1], "True")
            for name, rule in row.get("locations", {}).items():
                kind = g["location_table"][name][0]
                # What is not there on the 3DS is in none of this port's lists.
                if kind in g["UNUSED"] or (kind in g["THINGS"] and name not in g["registry"]):
                    continue
                place = r.Location.Location(name, location_type=kind, parent=region)
                self.enter(place, region, rule)
                if kind == "Shop":
                    self.shelves.append((place, place.access_rule, list(place.access_rules)))
                self.places.append(place)
            for name, rule in row.get("events", {}).items():
                event = r.Location.Location(name, location_type="Event", parent=region)
                self.enter(event, region, rule)
                event.item = r.Item.Item(name, event=True)
                event.item.world = self
        self.parser.create_delayed_rules()
        self.state = r.State.State(self)

    def stock(self, g):
        """What a shop sells brings its own demands, wherever it stands."""
        for place, rule, rules in self.shelves:
            place.access_rule, place.access_rules = rule, list(rules)
            holds = place.item.name
            for extra in (g["SHOP"].get(holds), "has_bottle" if holds in g["BOTTLED"] else None,
                          "found_bombchus" if holds.startswith("Buy Bombchu (") else None):
                if extra:
                    place.add_rule(self.parser.parse_rule(extra))

    def leave(self, r, region, name, rule):
        way = r.Entrance.Entrance("%s -> %s" % (region.name, name), region)
        way.connected_region, way.rule_string, way.world = name, rule, self
        self.parser.parse_spot_rule(way)
        region.exits.append(way)

    def enter(self, place, region, rule):
        place.rule_string, place.world = rule, self
        self.parser.parse_spot_rule(place)
        region.locations.append(place)

    def get_region(self, name):
        return self.names[name]

    def region_has_shortcuts(self, name):
        return "Dodongos Cavern" in self.settings.dungeon_shortcuts


def event_hook(r):
    def make(name, location):
        location.item = r.Item.Item(name, event=True)
        location.item.world = location.world
        return location.item
    r.RuleParser.make_event_item = make


def compare(job):
    audit, program, seed, worlds = job
    g, _ = generator(audit)
    r = reference(audit, g)
    event_hook(r)
    dice = random.Random(seed)
    lines, expected, described = [], [], []
    for number in range(worlds):
        mq = dice.random() < .5
        rows = g["worlds"][mq]
        plain = number % 8 == 0
        # Options: mostly the native game, sometimes anything the rules know
        chance = 0 if plain else dice.choice((.1, .4, .8))
        settings, entry = {}, ["%d" % mq]
        for name, i in g["settings"].items():
            if name == "keys_in_place":  # this port's own; the reference has only its own counts
                entry.append("s %d 0" % i)
            elif name in g["NATIVE"]:
                choices = g["values"].get(name)
                native = g["NATIVE"][name]
                value = native
                if dice.random() < chance:
                    value = dice.choice(choices) if choices else dice.randint(1, max(2, native))
                settings[name] = value
                entry.append("s %d %d" % (i, choices.index(value) if choices else value))
            else:
                value = dice.random() < (chance / 4 if name.startswith("logic_") else chance)
                settings[name] = value
                entry.append("s %d %d" % (i, value))
        for name in list(g["NATIVE"]):
            settings.setdefault(name, g["NATIVE"][name])
        for name in g["SWITCHES"]:
            settings.setdefault(name, False)
        for trial in ("Spirit", "Light", "Fire", "Shadow", "Water", "Forest"):
            settings.setdefault("skipped_trial_" + trial, False)
        settings.setdefault("night_start", False)
        world = World(r, g, mq, settings)
        index = {row[0]: i for i, row in enumerate(rows)}
        held = [(i, j, p) for i, (row, j, p) in enumerate((row, j, p) for row in rows for j, p in enumerate(row[3]))]
        real = [(i, p) for i, _, p in held if p[3] != 1]
        assert [p[0] for _, p in real] == [p.name for p in world.places]
        exits = [(i, row, k) for i, (row, k) in enumerate((row, k) for row in rows for k in range(len(row[2])))]
        for layout in range(6):
            fields = list(entry)
            state = world.state.copy()
            pool = [p[2] for _, p in real]
            if not (plain and layout == 0):
                dice.shuffle(pool)
            for (i, p), what, place in zip(real, pool, world.places):
                name = g["item_names"][what] if what else None
                place.item = r.Item.Item(name or "Recovery Heart")
                place.item.world = world
                fields.append("h %d %d" % (i, what))
            world.stock(g)
            start = {}
            for button in g["BUTTONS"].values():
                # Link has them all unless they are shuffled
                start[button] = not settings["shuffle_individual_ocarina_notes"] or dice.random() < .7
            if dice.random() < .8:
                for _ in range(dice.randint(0, 45)):
                    name = dice.choice(list(g["natives"]))
                    # Key rings are opened before a search starts.
                    if r.Item.Item(g["natives"][name][0]).solver_id is not None and "Key_Ring" not in name:
                        start[name] = start.get(name, 0) + 1
            for name in g["BUTTONS"].values():
                start.setdefault(name, 0)
            for name in ("Small_Key_Fire_Temple", "Small_Key_Spirit_Temple"):
                start.setdefault(name, 0)
            for name, count in start.items():
                fields.append("i %d %d" % (g["items"][name], count))
                for _ in range(count):
                    state.collect(r.Item.Item(g["natives"][name][0]))
            # Entrances: send some exits elsewhere
            moved = dice.sample(exits, dice.choice((0, 0, 5, 40)))
            lead = {i: dice.randrange(1, len(rows)) for i, _, _ in moved}
            flat = [e for region in world.regions for e in region.exits]
            assert len(flat) == len(exits)
            for i, row, k in exits:
                to = lead.get(i, row[2][k][0])
                flat[i].connected_region = world.regions[to]
                if i in lead:
                    fields.append("x %d %d" % (i, to))
            search = r.Search.Search([state])
            places = [p for region in world.regions for p in region.locations]
            # Its own collection loop, over every place which holds something
            search.collect_locations([p for p in places if p.item.solver_id is not None])
            for place in places:
                if place.item.solver_id is None and search.spot_access(place):
                    search._cache.visited_locations.add(place)
            answer = ""
            for age in ("child", "adult"):
                for region in world.regions:
                    mark = 0
                    if search.can_reach(region, age):
                        mark = 1 + 2 * bool(search.can_reach(region, age, 1)) + 4 * bool(search.can_reach(region, age, 2))
                    answer += str(mark)
                answer += " "
            seen = {}
            for place in places:
                if search.visited(place):
                    key = place.parent_region.name, place.name
                    seen[key] = seen.get(key, 0) + 1
            marks = ""
            for row in rows:
                for p in row[3]:
                    if " rule " in p[0] and p[3] == 1:
                        marks += "?"  # numbered differently by the two, and checked through what uses it
                    else:
                        marks += "1" if seen.get((row[0], p[0])) else "0"
            answer += marks + " %d" % search.state_list[0].won()
            lines.append(" ".join(fields))
            expected.append(answer)
            described.append((seed, number, layout, mq))
    given = subprocess.run([str(program), "--answer"], input="\n".join(lines) + "\n", capture_output=True, text=True,
                           check=True).stdout.splitlines()
    assert len(given) == len(expected)
    wrong, won, reached = [], 0, 0
    for mine, theirs, what in zip(given, expected, described):
        mine = mine.rsplit(" ", 1)[0]
        won += theirs.endswith("1")
        reached += theirs.split(" ")[2].count("1")
        if len(mine) != len(theirs) or any(b not in ("?", a) for a, b in zip(mine, theirs)):
            rows = g["worlds"][what[3]]
            a, b = mine.split(" "), theirs.split(" ")
            notes = ["%s %s: %s, reference %s" % (age, rows[i][0], x, y)
                     for age, p, q in (("child", a[0], b[0]), ("adult", a[1], b[1]))
                     for i, (x, y) in enumerate(zip(p, q)) if x != y]
            flat = [(row[0], p[0]) for row in rows for p in row[3]]
            notes += ["%s: %s, reference %s" % (flat[i], x, y) for i, (x, y) in enumerate(zip(a[2], b[2]))
                      if y != "?" and x != y]
            wrong.append((what, notes[:6]))
    return len(expected), won, reached, wrong


if __name__ == "__main__":
    audit, program = pathlib.Path(sys.argv[1]).resolve(), pathlib.Path(sys.argv[2]).resolve()
    worlds = int(sys.argv[3]) if len(sys.argv) > 3 else 96
    seed = int(sys.argv[4]) if len(sys.argv) > 4 else 1
    _, fresh = generator(audit)
    stored = (here.parent / "oot3d_vr_randomizer_logic.h").read_bytes().replace(b"\r\n", b"\n")
    assert fresh == stored, "run make_world_logic.py again"
    parts = 8
    jobs = [(audit, program, seed * 1000 + i, (worlds + parts - 1) // parts) for i in range(parts)]
    with concurrent.futures.ProcessPoolExecutor(parts) as workers:
        results = list(workers.map(compare, jobs))
    wrong = [w for x in results for w in x[3]]
    for what, notes in wrong[:8]:
        print(what, *notes, sep="\n    ")
    total = sum(x[0] for x in results)
    assert not wrong, "%d of %d worlds differ" % (len(wrong), total)
    print("Verified %d random worlds against the reference's search: %d won, %d places reached on average." % (
        total, sum(x[1] for x in results), sum(x[2] for x in results) // total))
