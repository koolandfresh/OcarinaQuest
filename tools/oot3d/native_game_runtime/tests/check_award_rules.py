"""Run the award rules against the game's own item code from a private EUR code.bin.

Usage: python check_award_rules.py code.bin awards-test [saves]
awards-test is the built vr_randomizer_awards_test.cpp. Needs the unicorn package.
"""
import random
import struct
import subprocess
import sys

from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_ARM
from unicorn.arm_const import (UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0,
                               UC_ARM_REG_R1, UC_ARM_REG_SP)

BASE, SAVE, STOP, PLAY, STACK = 0x100000, 0x587958, 0x7000000, 0x8000000, 0x9080000
GIVE, OWNED, TABLE = 0x376A78, 0x377A50, 0x53B99C
# Sound, effects, the magic meter and a medallion's scene change: nothing an award depends on.
QUIET = {0x37547C, 0x3738D0, 0x4BD9A8, 0x3318BC, 0x4BE050}

code = open(sys.argv[1], "rb").read()
cpu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
for start, size in ((BASE, 0x600000), (STOP, 0x1000), (PLAY, 0x10000), (STACK - 0x80000, 0x100000)):
    cpu.mem_map(start, size)
cpu.mem_write(BASE, code)
cpu.mem_write(PLAY + 0x20AC, struct.pack("<I", PLAY + 0x8000))  # Link, for the lens's effect
cpu.reg_write(UC_ARM_REG_C1_C0_2, cpu.reg_read(UC_ARM_REG_C1_C0_2) | 0xF << 20)
cpu.reg_write(UC_ARM_REG_FPEXC, 1 << 30)


def quiet(uc, address, _size, _user):
    if address in QUIET:
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))


for address in QUIET:
    cpu.hook_add(UC_HOOK_CODE, quiet, begin=address, end=address)


def call(address, *args):
    for register, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1), args):
        cpu.reg_write(register, value)
    cpu.reg_write(UC_ARM_REG_SP, STACK)
    cpu.reg_write(UC_ARM_REG_LR, STOP)
    cpu.emu_start(address, STOP, count=20000)
    assert cpu.reg_read(UC_ARM_REG_PC) == STOP
    return cpu.reg_read(UC_ARM_REG_R0)


def row(give):
    item, field = code[TABLE - BASE + 6 * (give - 1):][:2]
    return item, field


NONE = 0xFF
BOTTLES = range(18, 22)
CONTENTS = list(range(0x14, 0x21))
AMMO = {0x49: "bow", 0x4A: "bow", 0x4B: "bow", 0x3C: "sling", 0x69: "sling",
        **{g: "bombs" for g in (0x01, 0x65, 0x66, 0x67, 0x68)}}
HEARTS = {0x3D, 0x3E, 0x4F, 0x76}
NEW_BOTTLES = {0x0F, 0x14, 0x15}
FILLS = {0x10, 0x11, 0x12, 0x13, 0x50, 0x6C, 0x6D, 0x6E, 0x6F, 0x70}
# One slot holds a whole trade sequence, which is not shuffled. 0x5f is a spare
# row without a working item.
TRADES = {0x0B, 0x0E, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x47, 0x51, 0x52, 0x53,
          0x1D, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26}
STEPS = {0x80: "hook", 0x81: "strength", 0x82: "bombs", 0x83: "bow", 0x84: "sling",
         0x85: "wallet", 0x86: "scale", 0x87: "sticks", 0x88: "nuts", 0x89: "ocarina"}
SHIFTS = {"bow": (0, 7), "bombs": (3, 7), "strength": (6, 7), "scale": (9, 7), "wallet": (12, 3), "sling": (14, 7),
          "sticks": (17, 7), "nuts": (20, 7)}
MOST = {"bow": 3, "bombs": 3, "strength": 3, "scale": 2, "wallet": 2, "sling": 3, "sticks": 3, "nuts": 3}


def levels(save):
    upgrades = struct.unpack_from("<I", save, 0xB8)[0]
    result = {name: upgrades >> shift & mask for name, (shift, mask) in SHIFTS.items()}
    result["hook"] = {0x0A: 1, 0x0B: 2}.get(save[0x8C + 9], 0)
    result["ocarina"] = {7: 1, 8: 2}.get(save[0x8C + 7], 0)
    return result


def make(rng):
    save = bytearray(0x1600)
    items = [NONE] * 24
    owned = {name: rng.randint(0, most) for name, most in MOST.items()}
    upgrades = 0
    for name, (shift, _) in SHIFTS.items():
        upgrades |= owned[name] << shift
    for slot, name, item in ((0, "sticks", 0), (1, "nuts", 1), (2, "bombs", 2), (3, "bow", 3), (6, "sling", 6)):
        if owned[name]:
            items[slot] = item
            save[0xA6 + slot] = rng.randint(0, 10)  # Fits the smallest capacity
    items[7] = rng.choice((NONE, 7, 8))
    items[9] = rng.choice((NONE, 0x0A, 0x0B))
    for slot, item in ((4, 4), (5, 5), (8, 9), (10, 0x0C), (11, 0x0D), (12, 0x0E), (13, 0x0F), (14, 0x10), (15, 0x11),
                       (16, 0x12), (17, 0x13)):
        items[slot] = rng.choice((NONE, item))
    for slot in list(BOTTLES)[:rng.randint(0, 4)]:
        items[slot] = rng.choice(CONTENTS)
    save[0x8C:0x8C + 24] = bytes(items)
    # The C buttons can hold the same items as the slots.
    save[0x80:0x85] = bytes(rng.choice(items) for _ in range(5))
    save[0x85:0x89] = bytes(rng.randrange(24) for _ in range(4))
    struct.pack_into("<H", save, 0xB6, rng.choice((0x1100, 0x1111, 0x7777)))
    struct.pack_into("<I", save, 0xB8, upgrades)
    struct.pack_into("<HH", save, 0x42, *[rng.choice((0x30, 0x100, 0x130, 0x140))] * 2)
    return bytes(save)


def give(save, reward):
    cpu.mem_write(SAVE, save)
    call(GIVE, PLAY, row(reward)[0])
    return bytes(cpu.mem_read(SAVE, len(save)))


def chest(save, reward):
    """What the game's chest hands over: it swaps some items for a blue rupee."""
    cpu.mem_write(SAVE, save)
    item, field = row(reward)
    new = call(OWNED, item) == 0xFF
    return 0x4D if field & (0x40 if new else 0x20) else reward


def bottles(save):
    return sum(save[0x8C + slot] != NONE for slot in BOTTLES)


def loss(before, after):
    """Why Link is worse off, or an empty string."""
    old, new = levels(before), levels(after)
    for name in old:
        if new[name] < old[name]:
            return name
    changed = 0
    for slot in range(24):
        a, b = before[0x8C + slot], after[0x8C + slot]
        if slot in BOTTLES:
            changed += a != b
            if a != b and a not in (NONE, 0x14):
                return "bottle"
        elif a != NONE and b == NONE or slot not in (7, 9) and a != NONE and a != b:
            return f"slot {slot}"
        if slot < 16 and after[0xA6 + slot] < before[0xA6 + slot]:
            return f"ammunition {slot}"
    if changed > 1:
        return "bottles"
    if struct.unpack_from("<H", after, 0x42)[0] > 0x140:
        return "hearts"
    if struct.unpack_from("<H", before, 0xB6)[0] & ~struct.unpack_from("<H", after, 0xB6)[0]:
        return "equipment"
    return ""


rng = random.Random(0x3D5)
count = int(sys.argv[3]) if len(sys.argv) > 3 else 400
rewards = [g for g in range(1, 0x7C) if g not in TRADES and g != 0x5F] + list(STEPS)
saves = [make(rng) for _ in range(count)]
rows = "\n".join(f"{save[0x8C:0xA4].hex()} {struct.unpack_from('<I', save, 0xB8)[0]:x} "
                 f"{struct.unpack_from('<H', save, 0x42)[0]:x} {reward:x}" for save in saves for reward in rewards)
answers = subprocess.run([sys.argv[2], "--answer"], input=rows, capture_output=True, check=True, text=True).stdout.split()
assert len(answers) == len(saves) * len(rewards)
answers = iter(int(a, 16) for a in answers)
replaced, held = {}, 0
for save in saves:
    before = levels(save)
    for reward in rewards:
        award = next(answers)
        where = f"reward {reward:02x}, award {award:02x}, {before}, {save[0x8C:0xA4].hex()}"
        if not award:
            assert reward in NEW_BOTTLES and all(save[0x8C + slot] != NONE for slot in BOTTLES), where
            # The game would write over a full bottle, not add one.
            assert bottles(give(save, reward)) == 4, where
            held += 1
            continue
        after = give(save, award)
        assert not loss(save, after), (loss(save, after), where)
        assert bottles(after) == bottles(save) + (award in NEW_BOTTLES), where
        now = levels(after)
        if reward in STEPS:
            name = STEPS[reward]
            most = MOST.get(name, 2)
            step = before[name] + (2 if name in ("sticks", "nuts") and not before[name] else 1)
            assert now[name] == min(step, most), (now, where)
            assert all(now[other] == before[other] for other in now if other != name), (now, where)
            # A chest must not turn the upgrade into a rupee.
            assert chest(save, award) == award, where
        elif award != reward:
            # Replaced only when the game itself would take something away, waste it
            # or, for a refill without any bottle, add the bottle as well.
            game = give(save, reward)
            why = loss(save, game) or (
                "free bottle" if bottles(game) > bottles(save) else
                "wasted" if reward in FILLS and game[0x8C:0xA4] == save[0x8C:0xA4] else
                "ammunition" if reward in AMMO and not before[AMMO[reward]] else
                "hearts" if reward in HEARTS and struct.unpack_from("<H", save, 0x42)[0] >= 0x140 else "")
            assert why, where
            replaced.setdefault(reward, set()).add(why)
        if reward in AMMO and not before[AMMO[reward]]:
            # The game's own chests make the same exchange.
            assert award == 0x4D and chest(save, reward) == 0x4D, where
for reward, why in sorted(replaced.items()):
    print(f"{reward:02x}: {', '.join(sorted(why))}")
print(f"Verified {len(rewards)} rewards on {len(saves)} saves with the game's item code, {held} held back.")
