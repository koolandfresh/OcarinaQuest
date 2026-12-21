#!/usr/bin/env python3
"""VR dialogue rewrite: the game's control lines reworded for VR.

The rewrite is kept as edits against the player's own message file (rom:/message/eu/eu.qm), never as the game's
text: for each message, the length and hash of the English string it was written against, the length and hash of
the result, and the changed spans only (where, how long, the new bytes). The runtime (oot3d_vr_dialogue.cpp) applies
a message's spans only when the player's string is the one they were written against.

  generate  <eu.qm> <ltn16.qbf> <rewrite.csv> <out.inc> [--hold 0xID,...] [--allow-tags 0xID,...] [--report <file>]
      Reads the rewrite spreadsheet (columns id, language, edited: the text editor's tag syntax), checks each
      edited message (tags, the font's characters, box fit, the control tags kept) and writes the C++ table.
  verify    <original eu.qm> <patched eu.qm> <rewrite.csv> [--hold 0xID,...]
      Decodes a patched file and compares every message to the spreadsheet: the applied rows' edited text, every
      other message unchanged.
  roundtrip <eu.qm>
      Decodes and re-encodes every string and rebuilds the file: it must come out byte-identical.
"""
import argparse
import csv
import difflib
import hashlib
import struct
import sys

EU_SLOTS = {"en": 2, "de": 3, "fr": 4, "es": 6, "it": 8}
SLOTS = 9
RECORD = 96
HEADER = 16

# Control codes: value -> (parameter bytes, tag name or None (hex), logic). As the text editor's MessageCodec.
CODES = {
    0x00: (0, "end", True), 0x01: (0, "page", False), 0x02: (1, "shift", False), 0x03: (2, "goto", True),
    0x04: (0, "quick", False), 0x05: (0, "/quick", False), 0x06: (1, None, True), 0x07: (0, "event", True),
    0x08: (1, "wait", True), 0x0A: (1, "fade", True), 0x0B: (0, "name", False), 0x0C: (0, "ocarina", True),
    0x0E: (5, "sound", True), 0x0F: (1, "icon", True), 0x10: (1, "speed", False), 0x11: (3, "background", True),
    0x12: (0, "marathon_time", True), 0x13: (0, "race_time", True), 0x14: (0, "points", True),
    0x15: (0, "skulltulas", True), 0x16: (0, "fish_weight", True), 0x17: (0, "time", True),
    0x18: (1, "highscore", True), 0x19: (0, None, True), 0x1A: (4, "choice2", True), 0x1B: (6, "choice3", True),
    0x1C: (0, "br", False), 0x1D: (1, "color", False), 0x1E: (0, "center", False), 0x23: (1, None, True),
    0x24: (1, "btn", False), 0x25: (3, None, True), 0x26: (1, None, True), 0x27: (0, None, True),
    0x28: (0, None, True), 0x29: (0, None, True), 0x2A: (0, None, True), 0x2B: (0, None, True),
}
BY_NAME = {name.lower(): value for value, (_, name, _) in CODES.items() if name}
COLOURS = {"default": 0x00, "red": 0x41, "green": 0x42, "blue": 0x43, "lightblue": 0x44, "purple": 0x45,
           "yellow": 0x46, "black": 0x47}
COLOUR_NAMES = {v: k for k, v in COLOURS.items()}
BOX_WIDTH = 282
BOX_LINES = 4
BUTTON_WIDTH = 16


def fnv1a64(data: bytes) -> int:
    h = 0xCBF29CE484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


# ---- qm ----

def parse_qm(data: bytes):
    magic, version, count, reserved = struct.unpack_from("<4I", data, 0)
    if magic != 0x4D51:
        raise ValueError("not a QM file")
    entries = []
    for e in range(count):
        words = list(struct.unpack_from("<24I", data, HEADER + e * RECORD))
        slots = []
        for s in range(SLOTS):
            off, length = words[4 + s * 2], words[5 + s * 2]
            slots.append(data[off:off + length] if length else None)
        entries.append((words, slots))
    return (magic, version, reserved), entries


def build_qm(head, entries) -> bytes:
    magic, version, reserved = head
    count = len(entries)
    table_end = HEADER + count * RECORD
    text = bytearray()
    table = bytearray()
    for words, slots in entries:
        words = list(words)
        for s in range(SLOTS):
            b = slots[s]
            if not b:
                words[4 + s * 2] = 0
                words[5 + s * 2] = 0
                continue
            words[4 + s * 2] = table_end + len(text)
            words[5 + s * 2] = len(b)
            text += b
            while len(text) % 4:
                text.append(0)
        table += struct.pack("<24I", *words)
    return struct.pack("<4I", magic, version, count, reserved) + bytes(table) + bytes(text)


# ---- tags ----

def tokenize(raw: bytes):
    """[(kind, value)]: ('t', str) or ('c', (code, params))."""
    out, run, i = [], bytearray(), 0
    while i < len(raw):
        if raw[i] != 0x7F:
            run.append(raw[i])
            i += 1
            continue
        code = raw[i + 1]
        n = CODES[code][0]
        params = bytes(raw[i + 2:i + 2 + n])
        i += 2 + n
        if run:
            out.append(("t", run.decode("utf-8")))
            run = bytearray()
        if code == 0x00 and i == len(raw):
            break
        out.append(("c", (code, params)))
    if run:
        out.append(("t", run.decode("utf-8")))
    return out


def tag_text(code, params):
    n, name, _ = CODES[code]
    if code == 0x1C:
        return "\n"
    tag = name or "%02X" % code
    if n == 0:
        return "{" + tag + "}"
    if code == 0x1D and params[0] in COLOUR_NAMES:
        return "{color:" + COLOUR_NAMES[params[0]] + "}"
    return "{" + tag + ":" + params.hex().upper() + "}"


def decode(raw: bytes) -> str:
    return "".join(v.replace("{", "{{") if k == "t" else tag_text(*v) for k, v in tokenize(raw))


def parse(text: str):
    tokens, errors, run, i = [], [], [], 0

    def flush():
        if run:
            tokens.append(("t", "".join(run)))
            run.clear()

    while i < len(text):
        c = text[i]
        if c == "\r":
            i += 1
            continue
        if c == "\n":
            flush()
            tokens.append(("c", (0x1C, b"")))
            i += 1
            continue
        if c != "{":
            run.append(c)
            i += 1
            continue
        if text[i + 1:i + 2] == "{":
            run.append("{")
            i += 2
            continue
        close = text.find("}", i + 1)
        nxt = text.find("{", i + 1)
        if close < 0 or (0 <= nxt < close):
            errors.append("unclosed {")
            run.append(c)
            i += 1
            continue
        inside = text[i + 1:close].strip()
        i = close + 1
        name, _, arg = inside.partition(":")
        name, arg = name.strip(), arg.strip()
        code = None
        if len(name) == 2 and all(ch in "0123456789abcdefABCDEF" for ch in name) and int(name, 16) in CODES:
            code = int(name, 16)
        elif name.lower() in BY_NAME:
            code = BY_NAME[name.lower()]
        if code is None:
            errors.append("unknown tag {%s}" % inside)
            continue
        n = CODES[code][0]
        if n == 0:
            if arg:
                errors.append("{%s} takes no value" % name)
                continue
            params = b""
        elif code == 0x1D and arg.lower() in COLOURS:
            params = bytes([COLOURS[arg.lower()]])
        else:
            if len(arg) != n * 2 or not all(ch in "0123456789abcdefABCDEF" for ch in arg):
                errors.append("{%s:%s} needs %d hex digits" % (name, arg, n * 2))
                continue
            params = bytes.fromhex(arg)
        flush()
        tokens.append(("c", (code, params)))
    flush()
    return tokens, errors


def encode(tokens) -> bytes:
    out = bytearray()
    for k, v in tokens:
        if k == "t":
            out += v.encode("utf-8")
        else:
            out += bytes([0x7F, v[0]]) + v[1]
    return bytes(out + b"\x7f\x00")


def logic_tags(tokens):
    return [tag_text(*v) for k, v in tokens if k == "c" and CODES[v[0]][2]]


# ---- font and layout ----

def parse_font(data: bytes):
    if data[:3] != b"QBF":
        raise ValueError("not a QBF font")
    count = struct.unpack_from("<H", data, 4)[0]
    glyphs = {}
    for i in range(count):
        ch, index, left, width = struct.unpack_from("<HHBB", data, 16 + i * 8)
        glyphs[ch] = width
    return glyphs


def layout(tokens, font):
    """Pages of line widths, as the text editor's TextLayout."""
    pages = [[0]]
    x = 0
    swallow = False
    for k, v in tokens:
        if k == "t":
            swallow = False
            x += sum(font.get(ord(ch), 8) for ch in v)
            pages[-1][-1] = max(pages[-1][-1], x)
            continue
        code, params = v
        if code == 0x1C:
            if swallow:
                swallow = False
                continue
            pages[-1].append(0)
            x = 0
            continue
        swallow = False
        add = 0
        if code in (0x01, 0x08):
            pages.append([0])
            x = 0
            swallow = True
            continue
        if code == 0x02:
            add = params[0]
        elif code == 0x0B:
            add = sum(font.get(ord(ch), 8) for ch in "Link")
        elif code == 0x24:
            add = BUTTON_WIDTH
        elif code in (0x12, 0x13):
            add = sum(font.get(ord(ch), 8) for ch in '0:00"00')
        elif code in (0x14, 0x15, 0x18):
            add = sum(font.get(ord(ch), 8) for ch in "100")
        elif code == 0x16:
            add = sum(font.get(ord(ch), 8) for ch in "10")
        elif code == 0x17:
            add = sum(font.get(ord(ch), 8) for ch in "12:00")
        x += add
        pages[-1][-1] = max(pages[-1][-1], x)
    return pages


def check(edited_tokens, original_tokens, font):
    """Problems of an edited message: missing glyphs, changed control tags, lines or boxes too big."""
    issues = []
    missing = sorted({ch for k, v in edited_tokens if k == "t" for ch in v if ord(ch) not in font})
    if missing:
        issues.append("not in the font: " + " ".join(repr(m) for m in missing))
    if logic_tags(edited_tokens) != logic_tags(original_tokens):
        issues.append("control tags differ: %s -> %s" % (logic_tags(original_tokens), logic_tags(edited_tokens)))
    original_pages = layout(original_tokens, font)
    width = max([BOX_WIDTH] + [w for p in original_pages for w in p])
    lines = max([BOX_LINES] + [len(p) for p in original_pages])
    for n, page in enumerate(layout(edited_tokens, font), 1):
        if len(page) > lines:
            issues.append("box %d has %d lines (limit %d)" % (n, len(page), lines))
        for m, w in enumerate(page, 1):
            if w > width:
                issues.append("box %d line %d is %d px (limit %d)" % (n, m, w, width))
    return issues


# ---- spans ----

def pieces(raw: bytes):
    """Word-sized pieces of a message's bytes: a control code, a run of spaces, or a run of other text."""
    out, i = [], 0
    while i < len(raw):
        if raw[i] == 0x7F:
            n = 2 + CODES[raw[i + 1]][0]
        elif raw[i] == 0x20:
            n = 1
            while i + n < len(raw) and raw[i + n] == 0x20:
                n += 1
        else:
            n = 1
            while i + n < len(raw) and raw[i + n] not in (0x20, 0x7F):
                n += 1
        out.append(raw[i:i + n])
        i += n
    return out


def spans(original: bytes, edited: bytes):
    """[(at, length, new bytes)]: the changed spans of `original`, in order, that give `edited`."""
    a, b = pieces(original), pieces(edited)
    starts_a = [0]
    for p in a:
        starts_a.append(starts_a[-1] + len(p))
    out = []
    for tag, i1, i2, j1, j2 in difflib.SequenceMatcher(None, a, b, autojunk=False).get_opcodes():
        if tag == "equal":
            continue
        out.append((starts_a[i1], starts_a[i2] - starts_a[i1], b"".join(b[j1:j2])))
    # Spans one piece apart are joined (fewer, readable spans)
    merged = []
    for s in out:
        if merged and s[0] - (merged[-1][0] + merged[-1][1]) <= 1:
            at, length, new = merged[-1]
            gap = original[at + length:s[0]]
            merged[-1] = (at, s[0] + s[1] - at, new + gap + s[2])
        else:
            merged.append(s)
    return merged


def apply_spans(original: bytes, edits) -> bytes:
    out, cursor = bytearray(), 0
    for at, length, new in edits:
        out += original[cursor:at] + new
        cursor = at + length
    return bytes(out + original[cursor:])


# ---- the spreadsheet ----

def load_rows(path, hold, language="en"):
    rows = []
    with open(path, encoding="utf-8-sig", newline="") as f:
        for row in csv.DictReader(f):
            mid = int(row["id"], 16)
            edited = row.get("edited", "")
            if row.get("language", "en") != language or not edited.strip():
                continue
            rows.append((mid, row.get("status", ""), edited.replace("\r\n", "\n"), mid in hold))
    return rows


def cxx_bytes(data: bytes) -> str:
    out = []
    for b in data:
        if b in (0x22, 0x5C):
            out.append("\\" + chr(b))
        elif 0x20 <= b < 0x7F and b != 0x3F:   # '?' kept out of trigraph reach
            out.append(chr(b))
        else:
            out.append("\\%03o" % b)
    return '"' + "".join(out) + '"'


def generate(args):
    head, entries = parse_qm(open(args.qm, "rb").read())
    font = parse_font(open(args.font, "rb").read())
    by_id = {words[0]: slots for words, slots in entries}
    hold = {int(x, 16) for x in args.hold.split(",") if x} if args.hold else set()
    allow = {int(x, 16) for x in args.allow_tags.split(",") if x} if args.allow_tags else set()
    rows = load_rows(args.csv, hold, args.language)
    if not rows or len({r[0] for r in rows}) != len(rows):
        raise ValueError("Missing or duplicate dialogue rows for " + args.language)
    report, table, problems = [], [], 0
    for mid, status, edited, held in sorted(rows):
        original = by_id[mid][EU_SLOTS[args.language]]
        tokens, errors = parse(edited)
        new = encode(tokens)
        issues = errors + check(tokens, tokenize(original), font)
        if mid in allow:
            # Boxes left out on purpose: their control tags go with them
            issues = [i for i in issues if not i.startswith("control tags differ")]
        if held:
            report.append("0x%04X HELD (%s)" % (mid, status))
            continue
        if issues:
            problems += 1
            report.append("0x%04X PROBLEM %s" % (mid, "; ".join(issues)))
            continue
        if new == original:
            report.append("0x%04X same as the game's text" % mid)
            continue
        edits = spans(original, new)
        assert apply_spans(original, edits) == new
        table.append((mid, original, new, edits))
        report.append("0x%04X applied: %d bytes -> %d, %d span(s), %d new bytes" %
                      (mid, len(original), len(new), len(edits), sum(len(e[2]) for e in edits)))
    lines = [
        "// Generated by tools/oot3d/vr_dialogue/build_vr_dialogue.py: do not edit by hand.",
        f"// The VR rewrite of the game's control lines ({args.language}), as changed spans of the player's own messages:",
        "// {id, length and FNV-1a 64 of the string written against, length and hash of the result, spans}.",
        "// Spans: {offset in the original string, bytes replaced, new bytes}.",
        "",
    ]
    for mid, original, new, edits in table:
        lines.append("inline constexpr VrDialogueSpan kVrDialogue%04X[] = {" % mid)
        for at, length, data in edits:
            lines.append("    {%d, %d, %s, %d}," % (at, length, cxx_bytes(data), len(data)))
        lines.append("};")
    lines.append("inline constexpr VrDialogueEdit kVrDialogueEdits[] = {")
    for mid, original, new, edits in table:
        lines.append("    {0x%04X, %d, 0x%016XULL, %d, 0x%016XULL, kVrDialogue%04X, %d}," %
                     (mid, len(original), fnv1a64(original), len(new), fnv1a64(new), mid, len(edits)))
    lines.append("};")
    open(args.out, "w", encoding="utf-8", newline="\n").write("\n".join(lines) + "\n")
    summary = "%d rows with an edit: %d applied, %d held, %d with problems" % (
        len(rows), len(table), sum(1 for r in rows if r[3]), problems)
    report.append(summary)
    if args.report:
        open(args.report, "w", encoding="utf-8").write("\n".join(report) + "\n")
    print("\n".join(report))
    return 1 if problems else 0


def verify(args):
    _, before = parse_qm(open(args.original, "rb").read())
    _, after = parse_qm(open(args.patched, "rb").read())
    hold = {int(x, 16) for x in args.hold.split(",") if x} if args.hold else set()
    expected = {mid: edited for mid, _, edited, held in load_rows(args.csv, hold, args.language) if not held}
    if len(before) != len(after):
        print("FAIL: message count %d -> %d" % (len(before), len(after)))
        return 1
    failures, applied, same = 0, 0, 0
    for (wa, sa), (wb, sb) in zip(before, after):
        mid = wa[0]
        if wa[0] != wb[0] or wa[:4] != wb[:4]:
            print("FAIL 0x%04X: record words differ" % mid)
            failures += 1
            continue
        for s in range(SLOTS):
            if s == EU_SLOTS[args.language] and mid in expected:
                text = decode(sb[s])
                if text != expected[mid].replace("\r\n", "\n"):
                    print("FAIL 0x%04X: decoded text is not the spreadsheet's edited text" % mid)
                    failures += 1
                else:
                    applied += 1
            elif args.multilingual and s in EU_SLOTS.values() and s != EU_SLOTS[args.language]:
                continue
            elif sa[s] != sb[s]:
                print("FAIL 0x%04X slot %d: changed but not in the spreadsheet" % (mid, s))
                failures += 1
            else:
                same += 1
    print("verify: %d applied messages match the spreadsheet, %d other strings checked, %d failures" %
          (applied, same, failures))
    if applied != len(expected):
        print("FAIL: %d applied of %d expected" % (applied, len(expected)))
        failures += 1
    return 1 if failures else 0


def roundtrip(args):
    data = open(args.qm, "rb").read()
    head, entries = parse_qm(data)
    rebuilt = []
    for words, slots in entries:
        rebuilt.append((words, [encode(parse(decode(s))[0]) if s else s for s in slots]))
    again = build_qm(head, rebuilt)
    print("roundtrip:", "identical" if again == data else "DIFFERENT (%d vs %d bytes)" % (len(again), len(data)))
    return 0 if again == data else 1


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="command", required=True)
    g = sub.add_parser("generate")
    g.add_argument("--language", choices=EU_SLOTS, default="en")
    g.add_argument("qm")
    g.add_argument("font")
    g.add_argument("csv")
    g.add_argument("out")
    g.add_argument("--hold", default="")
    g.add_argument("--allow-tags", default="", help="ids whose control tags may differ (boxes left out)")
    g.add_argument("--report")
    v = sub.add_parser("verify")
    v.add_argument("--language", choices=EU_SLOTS, default="en")
    v.add_argument("--multilingual", action="store_true", help="check other EU languages in separate passes")
    v.add_argument("original")
    v.add_argument("patched")
    v.add_argument("csv")
    v.add_argument("--hold", default="")
    r = sub.add_parser("roundtrip")
    r.add_argument("qm")
    args = p.parse_args()
    return {"generate": generate, "verify": verify, "roundtrip": roundtrip}[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
