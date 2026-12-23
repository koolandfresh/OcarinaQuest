"""Compare the shuffled item pool with the reference's own, for random settings.

    python check_item_pool.py path/to/ootr-reference fill-test [cases] [seed]

Junk and what a bottle holds are drawn at random on both sides, so only their
numbers are compared.
"""
import collections
import pathlib
import random
import re
import subprocess
import sys
import types

sys.dont_write_bytecode = True
import check_world_logic as shared

audit, program = pathlib.Path(sys.argv[1]), sys.argv[2]
cases = int(sys.argv[3]) if len(sys.argv) > 3 else 400
random.seed(int(sys.argv[4]) if len(sys.argv) > 4 else 1)
g, _ = shared.generator(audit)
shared.reference(audit, g)
sys.modules["StartingItems"] = types.ModuleType("StartingItems")
sys.modules["StartingItems"].inventory = {}
location_list = sys.modules["LocationList"]
import Item
import ItemPool
from Dungeon import Dungeon

RANGES = ["remove", "startwith", "vanilla", "dungeon", "regional", "overworld", "any_dungeon", "keysanity", "reward", "fortress"]
FAR = {"regional", "overworld", "any_dungeon", "keysanity"}
GOALS = ["placed", "stones", "medallions", "dungeons", "tokens", "hearts", "triforce", "on_lacs"]
SONGS, PARTS = ["song", "dungeon", "any"], ["off", "dungeons", "overworld", "all"]
SIZES = ["ludicrous", "plentiful", "balanced", "scarce", "minimal"]
TRAPS = ["off", "normal", "on", "mayhem", "onslaught"]
PUZZLES = re.findall(r"^            '(.+?)':", re.search(r"\n    silver_rupee_pouches = .+?\n        \},", (
    audit / "SettingsList.py").read_text(encoding="utf-8"), re.S).group(0), re.M)
assert len(PUZZLES) == 22
FOUNTAIN, FORTRESS = ["closed", "adult", "open"], ["normal", "fast", "open"]
RINGS = list(g["DUNGEONS"]) + ["Thieves Hideout", "Treasure Chest Game"]
BOSS_TEMPLES = {"Forest Temple", "Fire Temple", "Water Temple", "Shadow Temple", "Spirit Temple"}
SWITCHES = ["scrubs", "cows", "sword", "ocarinas", "card", "beans", "merchants", "frogs", "hundred", "loach", "heart", "adult_shuffle"]


def draw():
    pick = lambda *names: RANGES.index(random.choice(names))
    far = ("regional", "overworld", "any_dungeon", "keysanity")
    c = {"mq": random.randrange(2), "maps": pick("remove", "startwith", "vanilla", "dungeon", *far),
         "compasses": pick("remove", "startwith", "vanilla", "dungeon", *far), "keys": pick("remove", "vanilla", "dungeon", *far),
         "bosskeys": pick("remove", "vanilla", "dungeon", *far), "ganon": pick("remove", "vanilla", "dungeon", *far),
         "hideout": pick("vanilla", "fortress", *far), "game": pick("remove", "vanilla", *far),
         "rewards": pick("vanilla", "reward", "dungeon", *far), "goal": random.choice([0] * 4 + list(range(1, 8))),
         "song": random.randrange(3), "tokens": random.randrange(4), "size": random.randrange(5), "trap": random.randrange(5)}
    c.update({s: random.randrange(2) for s in SWITCHES})
    c.update(skip=random.randrange(2), child=random.choice([0, 0x7ff, random.randrange(0x800)]),
             adult=random.choice([0, 0x7ff, random.randrange(0x800)]), triforce=random.choice([0, 0, 30]),
             rings=random.choice([0, 0, random.randrange(1 << 14)]), ringboss=random.randrange(2), fountain=random.randrange(3),
             fortress=random.randrange(3), blue=random.randrange(2))
    c.update(loose=random.randrange(4), pots=random.randrange(4), nopots=random.randrange(2), crates=random.randrange(4),
             nocrates=random.randrange(2), hives=random.randrange(2), wonders=random.randrange(2),
             silver=pick("remove", "vanilla", "dungeon", *far), pouches=random.choice([0, 0x3fffff, random.randrange(1 << 22)]),
             shops=random.randrange(6), notes=random.randrange(2))
    # The reference repeats every trade item except this one, so which was drawn matters.
    if c["size"] == 0:
        c["adult"] &= 0x3ff
        # It also repeats the Light Medallion, which can only be in one place here.
        if c["rewards"] == RANGES.index("dungeon"):
            c["rewards"] = RANGES.index("reward")
    return c


def theirs(c):
    far = lambda n: RANGES[c[n]]
    children, adults = ItemPool.child_trade_items, ItemPool.trade_items
    ganon = far("ganon") if c["goal"] == 0 else GOALS[c["goal"]]
    rewards = far("rewards").replace("keysanity", "anywhere")
    s = types.SimpleNamespace(
        zora_fountain=FOUNTAIN[c["fountain"]], shopsanity="off" if not c["shops"] else str(c["shops"] - 1), item_pool_value=SIZES[c["size"]], shuffle_child_trade=[
            n for i, n in enumerate(children) if c["child"] >> i & 1], adult_trade_shuffle=bool(c["adult_shuffle"]),
        adult_trade_start=[n for i, n in enumerate(adults) if c["adult"] >> i & 1], shuffle_kokiri_sword=bool(c["sword"]),
        shuffle_ocarinas=bool(c["ocarinas"]), shuffle_beans=bool(c["beans"]), gerudo_fortress=FORTRESS[c["fortress"]],
        shuffle_hideoutkeys=far("hideout"), shuffle_tcgkeys=far("game"), shuffle_gerudo_card=bool(c["card"]),
        shuffle_smallkeys=far("keys"), shuffle_bosskeys=far("bosskeys"), shuffle_ganon_bosskey=ganon,
        shuffle_silver_rupees=far("silver").replace("keysanity", "anywhere"), silver_rupee_pouches=[], shuffle_dungeon_rewards=rewards,
        shuffle_song_items=SONGS[c["song"]], shuffle_individual_ocarina_notes=bool(c["notes"]), triforce_hunt=bool(c["triforce"]),
        triforce_count_per_world=c["triforce"], tokensanity=PARTS[c["tokens"]], shuffle_scrubs="low" if c["scrubs"] else "off",
        blue_fire_arrows=bool(c["blue"]), shuffle_expensive_merchants=bool(c["merchants"]), shuffle_cows=bool(c["cows"]),
        shuffle_frog_song_rupees=bool(c["frogs"]), shuffle_100_skulltula_rupee=bool(c["hundred"]),
        shuffle_loach_reward="vanilla" if c["loach"] else "off",
        shuffle_gerudo_fortress_heart_piece="shuffle" if c["heart"] else "vanilla", shuffle_hideout_entrances=False,
        logic_rules="glitchless", shuffle_freestanding_items=PARTS[c["loose"]], shuffle_pots=PARTS[c["pots"]],
        shuffle_empty_pots=bool(c["nopots"]), shuffle_crates=PARTS[c["crates"]], shuffle_empty_crates=bool(c["nocrates"]),
        shuffle_beehives=bool(c["hives"]), shuffle_wonderitems=bool(c["wonders"]), fix_broken_drops=False, shuffle_map=far("maps"), shuffle_compass=far("compasses"), dungeon_shortcuts=[],
        scarecrow_behavior="vanilla", no_epona_race=False, junk_ice_traps=TRAPS[c["trap"]], starting_items={},
        random_starting_items_count=0, skip_reward_from_rauru="not_free")
    start, world = collections.Counter(), types.SimpleNamespace(settings=s, id=0)
    world.state = types.SimpleNamespace(collect=lambda item: start.update([item.name]))
    world.skip_child_zelda = bool(c["skip"])
    world.selected_adult_trade_item = random.choice(s.adult_trade_start) if s.adult_trade_start and not c["adult_shuffle"] else None
    world.keysanity = far("keys") in FAR | {"remove"}
    world.dungeon_mq = {d: bool(c["mq"]) for d in g["DUNGEONS"]}
    world.precompleted_dungeons = {d: False for d in g["DUNGEONS"]}
    rings = {d for i, d in enumerate(RINGS) if c["rings"] >> i & 1}
    world.keyring = lambda d: d in rings
    world.keyring_give_bk = lambda d: d in rings and d in BOSS_TEMPLES and bool(c["ringboss"]) and far("keys") != "vanilla"
    world.shop_prices = dict.fromkeys(range(8 * (c["shops"] - 1)), 100) if c["shops"] else {}
    world.randomized_starting_items, world.hinted_dungeon_reward_locations = {}, {}
    none = types.SimpleNamespace(search_groups={})
    world.distribution = types.SimpleNamespace(
        get_starting_item=lambda name: 0, alter_pool=lambda w, p: None, item_pool=None, collect_starters=lambda st: None,
        distribution=none, randomized_starting_items={})
    world.regions, places = [], {}
    files = ["Overworld", "Bosses"] + [d + (" MQ" if c["mq"] else "") for d in g["DUNGEONS"]]
    for row in (x for f in files for x in g["read"](g["reference"] / "data/World" / (f + ".json"))):
        region = types.SimpleNamespace(name=row["region_name"], dungeon_name=row.get("dungeon"), dungeon=None,
                                       is_boss_room=row.get("is_boss_room", False), places=list(row.get("locations", {})))
        world.regions.append(region)
    world.get_location = lambda name: places[name]
    world.dungeons = [Dungeon(world, d, None) for d in g["DUNGEONS"]]
    for region in world.regions:
        for name in region.places:
            kind, scene, _, _, holds, _ = g["location_table"][name]
            # A few things in rooms are not there on the 3DS.
            if kind not in g["UNUSED"] and (kind not in g["THINGS"] or name in g["registry"]):
                places[name] = types.SimpleNamespace(name=name, type=kind, scene=scene, vanilla_item=holds, dungeon=region.dungeon,
                                                     parent_region=region, disabled=None)
    here = {p.vanilla_item[:-1].split("(")[1] for p in places.values() if p.type == "SilverRupee"}
    world.silver_rupee_puzzles = lambda: [n for n in PUZZLES if n in here]
    s.silver_rupee_pouches = [n for i, n in enumerate(PUZZLES) if c["pouches"] >> i & 1 and n in here]
    world.get_locations = lambda: list(places.values())
    ItemPool.pending_junk_pool.clear()
    ItemPool.junk_pool[:] = list(ItemPool.junk_pool_base)
    if s.junk_ice_traps == "on":
        ItemPool.junk_pool.append(("Ice Trap", 10))
    elif s.junk_ice_traps in ("mayhem", "onslaught"):
        ItemPool.junk_pool[:] = [("Ice Trap", 1)]
    pool, placed = ItemPool.get_pool_core(world)
    own = [item.name for d in world.dungeons for item in d.get_restricted_dungeon_items()]
    if rewards == "vanilla":
        own = [n for n in own if Item.ItemInfo.items[n].type != "DungeonReward"]
    return pool, own, start


junk = {n for n, i in Item.ItemInfo.items.items() if i.junk is not None and i.junk >= -1}
bottles = set(ItemPool.normal_bottles)


def counted(names, trade):
    out = collections.Counter()
    for n in names:
        # Where the reference leaves an empty pot empty, this fill brings junk.
        out["junk" if n in junk or n == "Nothing" else "bottle" if n in bottles else "trade" if trade and n in ItemPool.trade_items else n] += 1
    return out


# The defaults with one thing changed first, as that shows best what is wrong
plain = dict.fromkeys(draw(), 0)
plain.update({n: RANGES.index("dungeon") for n in ("maps", "compasses", "keys", "bosskeys", "ganon")},
             hideout=2, game=2, silver=2, rewards=8, size=2, trap=1, adult=0x7ff)
drawn = [{**plain, "mq": mq, k: v} for mq in (0, 1) for other in [draw() for _ in range(6)] for k, v in other.items() if k != "mq"]
drawn += [draw() for _ in range(cases)]
cases = len(drawn)
bad = full = 0
answer = subprocess.run([program, "pool"], input="\n".join(" ".join(str(v) for v in c.values()) for c in drawn) + "\n",
                        capture_output=True, text=True)
assert answer.returncode == 0, answer.stderr[-2000:]
blocks = answer.stdout.strip().split("\n\n")
assert len(blocks) == cases, (len(blocks), cases)
for c, block in zip(drawn, blocks):
    try:
        pool, own, start = theirs(c)
    except RuntimeError as error:
        assert "Not enough junk" in str(error) and block == "full:", (error, block[:200])
        full += 1
        continue
    lines = dict(line.split(":", 1) for line in block.split("\n"))
    ours = {k: [x for x in v.split("|") if x] for k, v in lines.items()}
    trade = not c["adult_shuffle"]
    # Which of the goods beyond the fixed ones the shops have is drawn at random.
    goods = [n for n in pool if Item.ItemInfo.items[n].type == "Shop"]
    pool = [n for n in pool if Item.ItemInfo.items[n].type != "Shop"]
    fixed = collections.Counter(ItemPool.min_shop_items) if c["shops"] else collections.Counter()
    sold = collections.Counter(ours["wares"])
    assert len(goods) == len(ours["wares"]) and not fixed - sold and not fixed - collections.Counter(goods), (c["shops"], sold)
    for name, a, b in (("pool", pool, ours["pool"]), ("dungeons", own, ours["dungeons"]), ("start", list(start.elements()), ours["start"])):
        # Ocarina notes which are not shuffled are part of every world here.
        a, b = (counted((n for n in x if name != "start" or not n.startswith("Ocarina ")), trade) for x in (a, b))
        if a != b:
            print(name, "theirs only", dict(a - b), "ours only", dict(b - a))
            print(" ", sum(a.values()), "and", sum(b.values()), "items, letters", a["Rutos Letter"], b["Rutos Letter"], "bottles", a["bottle"], b["bottle"])
            print("  with", {k: v for k, v in c.items() if v != plain[k]})
            bad += 1
            if bad > 5:
                sys.exit("Different.")
assert not bad
print("%d item pools match. In %d of them there is too little room for everything." % (cases, full))
