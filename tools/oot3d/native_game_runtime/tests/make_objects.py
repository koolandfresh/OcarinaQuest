"""Write the checks which are things in a room: pots, crates, rupees, beehives and more.

    python make_objects.py path/to/ootr-parity-audit

The folder needs LocationList.py from the v9.1 tag and rooms.json, the actor
numbers of each room's own list: {"scene/master quest/room/setup": [id, ...]}. A
silver rupee is [id, params]. The reference names a thing by its place in that
list, counted from 1. Where the 3DS changed a list, things of one kind keep their
order. Fills the marked part of oot3d_vr_randomizer_locations.h and writes
oot3d_vr_randomizer_objects.h.
"""
import collections
import importlib.util
import json
import pathlib
import re
import sys

sys.dont_write_bytecode = True
here = pathlib.Path(__file__).resolve().parent.parent
audit = pathlib.Path(sys.argv[1])
spec = importlib.util.spec_from_file_location("LocationList", audit / "LocationList.py")
module = importlib.util.module_from_spec(spec)
sys.modules["LocationList"] = module
spec.loader.exec_module(module)
rooms = json.loads((audit / "rooms.json").read_text())

# Which source each kind belongs to, and the actors it can be
KINDS = {"SilverRupee": ("SilverSource", {0x117}), "Pot": ("PotSource", {0x111}), "FlyingPot": ("PotSource", {0x11d}),
         "Crate": ("CrateSource", {0x1a0}), "SmallCrate": ("CrateSource", {0x110}), "Freestanding": ("RupeeSource", {0x15, 0x15c, 0xbb}),
         "RupeeTower": ("RupeeSource", {0x15, 0x1ab}), "Wonderitem": ("WonderSource", {0x112}), "Beehive": ("HiveSource", {0x19e})}
ORDER = ["SilverSource", "PotSource", "CrateSource", "RupeeSource", "WonderSource", "HiveSource"]
TITLES = {"SilverSource": "Silver rupees", "PotSource": "Pots", "CrateSource": "Crates", "RupeeSource": "Loose rupees, hearts and the like",
          "WonderSource": "Invisible items", "HiveSource": "Beehives"}
LAYOUTS = set(range(10)) | {11, 13}     # Scenes with a Master Quest layout of their own

wanted = collections.defaultdict(list)  # room list -> [(index in it, part, name, kind)]
facts = {}
for name, (kind, scene, default, _, vanilla, _) in ((n, v[:6]) for n, v in module.location_table.items()):
    if kind not in KINDS:
        continue
    mq = scene in LAYOUTS and " MQ " in name
    facts[name] = (KINDS[kind][0], 0 if scene not in LAYOUTS else 2 if mq else 1, scene)
    for spot in default if isinstance(default, list) else [default]:
        room, setup, index = spot[:3]
        # One grotto room serves several grottos. The second number is the grotto's.
        key = (scene, int(mq), room, 0 if scene == 62 else setup)
        # The tower's pots stand in a room of their own here.
        if scene == 10:
            key = (10, 0, 8, 0)
        wanted[key].append((index - 1, spot[3] if len(spot) > 3 else 0, name, kind, setup))

found = collections.defaultdict(list)   # name -> [(room, setup, index, part)]
lost = collections.defaultdict(list)
for key, wants in sorted(wanted.items()):
    here_ids = [a[0] if isinstance(a, list) else a for a in rooms.get("%d/%d/%d/%d" % key, [])]
    exact = all(w[0] < len(here_ids) and here_ids[w[0]] in KINDS[w[3]][1] for w in wants)
    places = {}
    if exact:
        places = {(w[0], w[3]): w[0] for w in wants}
    else:
        # The lists differ. Things which are where they should be stay, unless there are as many of a kind in both, or fewer here.
        for kinds in {frozenset(KINDS[w[3]][1]) for w in wants}:
            group = sorted({(w[0], w[3]) for w in wants if KINDS[w[3]][1] == kinds})
            there = [i for i, a in enumerate(here_ids) if a in kinds]
            if len(group) >= len(there):
                places.update(zip(group, there))
                continue
            kept = {g: g[0] for g in group if g[0] in there}
            left, spare = [g for g in group if g not in kept], [i for i in there if i not in kept.values()]
            if len(left) <= len(spare) and len(spare) == 1:
                kept.update(zip(left, spare))
            places.update(kept)
    for index, part, name, kind, setup in wants:
        if (index, kind) in places:
            found[name].append((key[2], setup, places[index, kind], part))
        else:
            lost[name].append((key, index))
for name in [n for n in lost if n not in found]:
    print("no such thing on the 3DS:", name, facts[name], lost[name][:2])

rows, things, count = [], [], collections.Counter()
for source in ORDER:
    numbers = collections.defaultdict(list)
    for name, (kind, bank, scene) in facts.items():
        if kind == source:
            numbers[bank, scene].append(name)
    rows.append("    // " + TITLES[source])
    for (bank, scene), names in sorted(numbers.items()):
        assert len(names) < 256
        for flag, name in enumerate(names):
            # A number stays taken by a thing which is not there.
            if name not in found:
                continue
            count[source] += 1
            rows.append('    {%s, %s, %d, %d, "%s"},' % (source, ("Both", "NormalQuest", "MasterQuest")[bank], scene, flag, name))
            for room, setup, index, part in sorted(set(found[name])):
                things.append((scene, bank, room, setup, index, part, 12 + ORDER.index(source), flag))
things.sort()
assert len({t[:6] for t in things}) == len(things), [t for t, n in collections.Counter(t[:6] for t in things).items() if n > 1][:9]

# Which rooms have lists of their own for a time of day or a scene, beside the first
own = collections.defaultdict(int)
for key in rooms:
    scene, _, room, setup = map(int, key.split("/"))
    if setup:
        assert setup < 16
        own[scene, room] |= 1 << setup
path = here / "oot3d_vr_randomizer_locations.h"
text = path.read_text(encoding="utf-8")
first, last = "    // Things in rooms, by tests/make_objects.py\n", "    // End of things\n"
if first not in text:
    end = text.index("};\n\nconstexpr const Location* FindLocation")
    text = text[:end] + first + last + text[end:]
text = text[:text.index(first) + len(first)] + "\n".join(rows) + "\n" + text[text.index(last):]
path.write_text(text, encoding="utf-8", newline="\n")
out = """// Generated by tests/make_objects.py. Do not edit.
// Where the checks are which are things in a room: which entry of the room's own
// list of actors makes each one. Positions stay in the game's files.
#pragma once
#include <cstdint>

namespace Oot3dA32Window::Randomizer {

// Bank, Source and Flag are the registry's. Setup is the child's day and night, then the
// adult's, or the grotto's own number. Part counts what one actor drops, from 1.
struct Thing { uint8_t Scene, Bank, Room, Setup, Index, Part, Kind, Flag; };
// Rooms with more lists than the first: a bit for each setup which has its own
struct RoomLists { uint8_t Scene, Room; uint16_t Setups; };
inline constexpr RoomLists OwnLists[] = {
%s
};
inline constexpr Thing Things[] = {
%s
};

} // namespace Oot3dA32Window::Randomizer
""" % ("\n".join("    " + " ".join("{%d,%d,0x%x}," % (*at, own[at]) for at in sorted(own)[i:i + 10]) for i in range(0, len(own), 10)), "\n".join("    " + " ".join("{%s}," % ",".join(map(str, t)) for t in things[i:i + 7])
                                             for i in range(0, len(things), 7)))
(here / "oot3d_vr_randomizer_objects.h").write_text(out, encoding="utf-8", newline="\n")
print(dict(count), len(things), "places,", sum(count.values()), "checks")
