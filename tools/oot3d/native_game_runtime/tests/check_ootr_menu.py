"""Check rendered setting text against a local OoTR v9.1 checkout, without importing it.

Usage: python check_ootr_menu.py path/to/OoT-Randomizer
Only supported fields are checked. This is not a world-logic or coverage test.
"""
import ast
import json
from pathlib import Path
import re
import sys

root = Path(sys.argv[1])
native = Path(__file__).resolve().parents[1]


def read(path):
    return path.read_text(encoding="utf-8-sig")


menu = read(native / "oot3d_vr_file_select.cpp")
rules = read(native / "oot3d_vr_randomizer.h")
mapping = root / "data/settings_mapping.json"
tabs = json.loads(read(mapping if mapping.exists() else root / mapping.name))["Tabs"]
settings = {}
for node in ast.walk(ast.parse(read(root / "SettingsList.py"))):
    if isinstance(node, ast.Assign) and isinstance(node.value, ast.Call) and isinstance(node.targets[0], ast.Name):
        settings[node.targets[0].id] = {kw.arg: kw.value for kw in node.value.keywords}


def array(source, symbol):
    return source.split(symbol + "[] = {", 1)[1].split("};", 1)[0]


def labels(source, symbol):
    return re.findall(r'"([^"]+)"', array(source, symbol))


pages, table = read(native / "oot3d_vr_randomizer_menu.h"), read(native / "oot3d_vr_randomizer_settings.h")
assert labels(menu, "kPoolTabs") == [t["text"] for t in tabs if t["text"] in labels(menu, "kPoolTabs")]


# The distributions come from data files of the reference. These are the ones with a name there.
distributions = ["Balanced", "Strong", "Tournament", "Useless", "Very Strong"]


def choices(key):
    if key == "hint_dist":
        return distributions
    given = ast.literal_eval(settings[key]["choices"])
    return list(given.values()) if isinstance(given, dict) else list(given)


def constant(key, name):
    return ast.literal_eval(settings[key][name])


# Each stored setting has the reference's name, choices, order and default.
# The seed's own version is no setting and has no line.
hidden = {"generation"}
rows = {}
for kind, key, label, rest in re.findall(r'^    (Pick|List|Number|Switch)\("(\w+)", "([^"]+)"(.*)\),$', table, re.M):
    if key in hidden:
        rows[key] = label
        continue
    assert label == constant(key, "gui_text"), (key, label, constant(key, "gui_text"))
    rest = [x.strip() for x in rest.split(",")[1:]]
    if kind in ("Pick", "List"):
        shown = re.findall(r'"((?:[^"\\]|\\.)+)"', re.search(r"\* " + rest[0] + r"\[\] = \{(.*?)\};", table, re.S).group(1))
        known = choices(key)
        assert [x for x in known if x in shown] == shown, (key, shown, known)
    if kind == "Pick":
        keys = [x.lower().replace(" ", "_") for x in distributions] if key == "hint_dist" else list(ast.literal_eval(settings[key]["choices"]))
        assert keys[known.index(shown[int(rest[2])])] == constant(key, "default"), key
    elif kind == "Number":
        # Its own window stops some of them earlier than the setting does.
        most = constant(key, "gui_params").get("web:max", constant(key, "maximum")) if "gui_params" in settings[key] else constant(key, "maximum")
        assert [int(rest[0]), int(rest[1]), int(rest[3])] == [constant(key, "minimum"), most, constant(key, "default")], key
    elif kind == "Switch":
        assert (rest[1:] == ["true"]) == bool("default" in settings[key] and constant(key, "default")), key
    rows[key] = label
names = re.findall(r"\b(\w+)\b", re.sub(r"//.*", "", re.search(r"enum Field : unsigned \{(.*?)FieldCount", table, re.S).group(1)))
assert len(names) == len(rows), (len(names), len(rows))
fields = dict(zip(names, rows))
own = {"Age": "starting_age", "Interiors": "shuffle_interior_entrances", "Spawns": "spawn_positions",
       "KokiriSword": "shuffle_kokiri_sword", "Maps": "shuffle_map", "Compasses": "shuffle_compass",
       "Damage": "damage_multiplier", "Time": "starting_tod", "HeroMode": "no_collectible_hearts"}

# The pages follow the reference's tabs, sections and order. What the headset
# cannot honour is left out.
shown = []
parts = re.findall(r'Part\((\w+), "([^"]+)", (\w+)\)', pages)
tab_names = {"MainRules": "Main Rules", "DetailedLogic": "Detailed Logic", "StartingInventory": "Starting Inventory", "OtherRules": "Other"}
for tab in tab_names:
    there = next(t for t in tabs if t["text"] == tab_names[tab])
    # The reference's first section of Detailed Logic has no title.
    sections = [s["text"] or "General" for s in there["sections"]]
    ours = [name for page, name, _ in parts if page == tab]
    assert [s for s in sections if s in ours] == ours, (tab, ours, sections)
    for page, name, lines in parts:
        if page != tab:
            continue
        # Three lines have an older and a newer form, of which only one is ever shown.
        order = next(s for s in there["sections"] if (s["text"] or "General") == name)["settings"]
        if name == "Open":                      # The reference has lines above its first section.
            order = there["sections"][0]["settings"] + order
        here = [own[a[5:]] if a.startswith("Own::") else fields[a[3:]] for a in
                re.findall(r"^    \{((?:Own|O)::\w+),", re.search(r"constexpr Line " + lines + r"\[\] = \{\n(.*?)^\};", pages, re.S | re.M).group(1), re.M)]
        here = list(dict.fromkeys(here))
        assert [x for x in order if x in here] == here, (name, here, order)
        shown += here
left = set(rows) - set(shown) - hidden
assert not left, left
for rule, label in re.findall(r'\{Own::(\w+), "([^"]+)"', pages):
    assert label == constant(own[rule], "gui_text"), (rule, label)
for key in ("disabled_locations", "start_with_consumables", "start_with_rupees", "starting_hearts", "add_random_starting_items",
            "random_starting_items_exclude", "random_starting_items_count"):
    assert any(constant(key, "gui_text") in text for text in (menu, pages)), (key, constant(key, "gui_text"))


assert labels(pages, "InteriorChoices") == choices("shuffle_interior_entrances")
assert labels(read(native / "oot3d_vr_randomizer_starting.h"), "Types") == choices("random_starting_items_exclude")
assert labels(read(native / "oot3d_vr_randomizer_starting.h"), "DamageLabels") == choices("damage_multiplier")
assert labels(rules, "Times") == choices("starting_tod")
for key in ("shuffle_map", "shuffle_compass"):
    # VR cycles starting at the default and wraps at the end of the supported subset.
    values = choices(key)[:4]
    assert labels(rules, "GuideLabels") == values[-1:] + values[:-1]
for key in ("starting_age", "spawn_positions"):
    for name in choices(key):
        assert f'"{name}"' in (rules if key == "starting_age" else pages)

starters = set()
for call in ast.walk(ast.parse(read(root / "StartingItems.py"))):
    if isinstance(call, ast.Call) and getattr(call.func, "id", "") == "_entry":
        label = next((kw.value for kw in call.keywords if kw.arg == "gui_text"), call.args[-1])
        text = ast.literal_eval(label)
        starters.add(text.capitalize() if len(call.args) == 1 and label is call.args[0] else text)
missing = set(labels(menu, "kStarters")) - starters - {"Start with Consumables"}
assert not missing, missing

locations = read(root / "LocationList.py")
sources = {"Chest": "ChestSource", "Collectable": "FreestandingSource", "BossHeart": "BossHeartSource", "NPC": "GiftSource"}
numbered = {"Song": "SongSource", "Boss": "RewardSource", "Cutscene": "CutsceneSource", "GS Token": "TokenSource",
            "Shop": "ShopSource", "Scrub": "ScrubSource", "GrottoScrub": "ScrubSource", "MaskShop": "MaskSource"}
checks = {(sources[kind], name): (int(scene, 16), int(flag, 16), item) for name, kind, scene, flag, item in
          re.findall(r'\("([^"]+)",\s+\("(Chest|Collectable|BossHeart|NPC)",\s+(0x\w+),\s+(0x\w+),'
                     r'\s+(?:None|\([^\']*\)|\[[^\']*\]),\s+[\'"]([^\'"]+)[\'"]', locations)}
rewards = dict((int(code, 16), name) for code, name in re.findall(
    r'\{(0x\w+), "([^"]+)"\}', array(read(native / "oot3d_vr_randomizer_report.h"), "ItemNames")))
plain = set(re.findall(r'\("([^"]+)",\s+\("([^"]+)",', locations))
placed = {"SilverSource", "PotSource", "CrateSource", "RupeeSource", "WonderSource", "HiveSource"}
names_of = {name for name, _ in re.findall(r'\("([^"]+)",\s*\("([^"]+)",', locations)}
registry, listed, other = {}, set(), set()
for source, bank, scene, flag, name in re.findall(
        r'\{(\w+), (\w+), (\d+), (\d+), "([^"]+)"\}',
        array(read(native / "oot3d_vr_randomizer_locations.h"), "Locations")):
    if source in placed:                                 # Found by what stands in the 3DS rooms: see make_objects.py.
        assert name in names_of, name
        assert (" MQ " in name) == (bank == "MasterQuest"), name
        continue
    if source in numbered.values():
        assert any((name, k) in plain for k, v in numbered.items() if v == source), name
        other.add(name)
        continue
    assert checks[source, name][:2] == (int(scene), int(flag)), name
    assert (" MQ " in name) == (bank == "MasterQuest"), name
    listed.add((source, name))
    if source == "ChestSource":
        for quest in {"Both": (0, 1), "NormalQuest": (0,), "MasterQuest": (1,)}[bank]:
            assert registry.setdefault((quest, int(scene), int(flag)), name) == name
assert listed == set(checks), listed ^ set(checks)
assert other == {name for name, kind in plain if kind in numbered}, other ^ {name for name, kind in plain if kind in numbered}
total = 0
for table in ("Forest", "Normal", "Master", "Guides", "LaterGuides", "Gear", "Supplies", "MasterSupplies"):
    block = re.search(r"constexpr Chest " + table + r"\[.*?= \{(.*?)\};", rules, re.S).group(1)
    ids = re.findall(r"\{(\d+),\s*(0x\w+),", block)
    assert ids
    for i, (scene, params) in enumerate(ids):
        mq = i >= len(ids) // 2 if table in ("Guides", "LaterGuides", "Gear") else table.startswith("Master")
        name = registry[mq, int(scene), int(params, 16) & 31]
        # Maps and compasses drop the dungeon name in the report.
        vanilla = re.sub(r"^(Map|Compass) .*", r"\1", checks["ChestSource", name][2])
        # The 3DS room data holds a heart where the reference lists an ice trap.
        if name == "Spirit Temple First Mirror Left Chest":
            assert vanilla == "Ice Trap"
            vanilla = "Recovery Heart"
        assert rewards[int(params, 16) >> 5 & 127] == vanilla, (name, vanilla)
        total += 1
assert "Mido" not in menu.split("void DrawPoolSettings", 1)[1].split("void DrawAsk", 1)[0]
print(f"Verified {len(tab_names)} tabs, {len(shown)} settings, starting items, {len(listed) + len(other)} locations and {total} pool chests.")
