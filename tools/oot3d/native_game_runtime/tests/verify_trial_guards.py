"""Check a VR_TRIALS_TRACE log from a completed guard encounter.

Use TRIAEVUM_VR_TRIALS_TRACE=1. The PC fake headset can shorten the run
with TRIAEVUM_VR_TRIALS_TEST_HALL=1 and TRIAEVUM_VR_TRIALS_TEST_GUARDS=1.
Leave TRIAEVUM_VR_TRIALS_TEST_CLEAR unset for manual combat.
"""
import argparse
from pathlib import Path
import re


def check(log, count):
    spawn = re.search(r"ground (\d+)/(\d+) (?:Two possessed Hylian guards|Possessed Hylian guard),", log)
    assert spawn, "missing guard wave"
    wave, total = spawn.groups()
    start = log.rindex("fitted guard to En_Ik", 0, spawn.start())
    end = log.index(f"ground wave {wave} of {total} cleared", start)
    fight = log[start:end]
    assert fight.count("fitted guard to En_Ik") == 1
    sites = re.findall(r"0x113:FF02 at (-?\d+) (-?\d+) \((\d+)/(\d+)\)", fight)
    assert len(sites) == count and len({(x, z) for x, z, _, _ in sites}) == count, sites
    assert [(int(i), int(n)) for _, _, i, n in sites] == [(i+1, count) for i in range(count)]
    assert fight.count("knight: tick 1 phase ") == count
    assert "knight: choose " in fight
    hp = {}
    hits = {}
    for actor, weight, before in re.findall(r"knight: ([0-9A-F]{8}) hit x([123]) at (\d+) HP", fight):
        health = hp.setdefault(actor, 27)
        assert health == int(before) and health > 0, (actor, health, before)
        hp[actor] = max(0, health - 3*int(weight))
        hits.setdefault(actor, []).append(int(weight))
    assert len(hp) == count and not any(hp.values()), hp
    assert len(re.findall(r"phase 2 action \w+ hp 0 ", fight)) >= count
    retired = log.index("group 6 retired", end)
    following = log.index(f"ground {int(wave)+1}/{total} ", end)
    assert retired < following and "knight:" not in log[end:following]
    print(f"Wave {wave}/{total} cleared, archive retired, next wave spawned. Hit weights {hits}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("normal", "mq"))
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    check(args.log.read_text(errors="replace"), 2 if args.mode == "mq" else 1)
