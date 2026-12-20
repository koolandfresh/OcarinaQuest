"""Read Quest 'area pacing' windows from native-stderr logs and write CSV to stdout.

The runtime logs arrivals, panel transitions and slow windows selectively.
Never infer session-average FPS from this subset.
"""
import argparse
import csv
from pathlib import Path
import re
import sys

PATTERN = re.compile(
    r"area pacing scene (-?\d+) -> (-?\d+), entry ([01]), play (\d+) fresh / (\d+) refreshes at "
    r"([\d.]+) Hz, (\d+) skipped, panel (\d+) refreshes, end scale level (-?\d+), "
    r"window peaks game ([\d.]+) ms, eyes ([\d.]+) ms, GPU ([\d.]+) ms, "
    r"submit to done ([\d.]+) ms, (\d+) draws"
)
FIELDS = ("log", "line", "previous", "scene", "phase", "arrival", "fresh", "refreshes", "hz",
          "play_fps", "skipped", "panel_refreshes", "scale_level", "game_max_ms",
          "eyes_max_ms", "gpu_max_ms", "submit_max_ms", "draws_max")


def window(line):
    match = PATTERN.search(line)
    if not match:
        return None
    src, dst, entry, fresh, periods, hz, skipped, panel, scale, *peaks = match.groups()
    if int(periods) == 0 or float(hz) <= 0:
        return None
    if int(panel):
        phase = "mixed-panel"
    elif int(src) < 0 or int(dst) < 0:
        phase = "unknown"
    elif src != dst:
        phase = "transition"
    elif int(entry):
        phase = "arrival"
    else:
        phase = "play"
    fps = float(hz) * int(fresh) / int(periods)
    return (src, dst, phase, entry, fresh, periods, hz, f"{fps:.2f}", skipped, panel, scale, *peaks)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    args = parser.parse_args()
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(FIELDS)
    count = 0
    for path in args.logs:
        with path.open(encoding="utf-8", errors="replace") as stream:
            for number, line in enumerate(stream, 1):
                row = window(line)
                if row:
                    writer.writerow((path.name, number, *row))
                    count += 1
    if not count:
        print("No usable area pacing windows. Check the build and SpaceWarp settings.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
