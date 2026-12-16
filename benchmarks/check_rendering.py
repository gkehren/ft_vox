"""Check one opt-in Rendering V2 CSV and optionally compare a matched run."""

import argparse
import csv
import math
from pathlib import Path

SCENES = """meadow plains mountains forest dry sky fog_frost_dawn sunset midnight water_shore
river_lake water_cave_lava underwater_deep water_shallow_top cave_emissive""".split()
PASSES = ("GPU Frame", "Shadow", "Opaque", "Water", "Sky", "Post", "Composite", "CPU Record")


def load(path):
    rows = {}
    memory = {}
    sizes = set()
    with path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            sizes.add((int(row["width"]), int(row["height"])))
            view = row["scene"], int(row["tier"])
            key = (*view, row["metric"])
            values = tuple(float(row[p]) for p in ("p50", "p95", "p99"))
            if key in rows or int(row["n"]) != 200:
                raise ValueError(f"{path}: duplicate or incomplete {key}")
            if not (0 <= values[0] <= values[1] <= values[2] < math.inf):
                raise ValueError(f"{path}: invalid percentiles {key}")
            size = int(row["local_bytes"])
            if size <= 0 or memory.setdefault(view, size) != size:
                raise ValueError(f"{path}: inconsistent allocations {view}")
            rows[key] = values
    if len(sizes) != 1 or next(iter(sizes)) not in {(1920, 1080), (2560, 1440), (3440, 1440)}:
        raise ValueError(f"{path}: invalid extent")
    if set(memory) != {(s, t) for s in SCENES for t in range(4)}:
        raise ValueError(f"{path}: wrong scene or tier coverage")
    for scene, tier in memory:
        required = PASSES + (("SSAO", "AA (FXAA)") if tier else ())
        for metric in required:
            if (scene, tier, metric) not in rows:
                raise ValueError(f"{path}: missing {scene}/{tier}/{metric}")
    return next(iter(sizes)), rows, memory


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path, nargs="?")
    args = parser.parse_args()
    try:
        size, base, memory = load(args.baseline)
        if args.candidate:
            other_size, candidate, allocations = load(args.candidate)
    except (OSError, KeyError, TypeError, ValueError, csv.Error) as error:
        parser.error(str(error))
    if not args.candidate:
        print(f"{args.baseline}: 60 views, {len(base)} complete intervals")
        return 0
    if size != other_size or base.keys() != candidate.keys():
        parser.error("extent or recorded intervals changed, review comparability")
    flags = 0
    for key, before in base.items():
        for label, ref, value, fraction in zip(
            ("p50", "p95", "p99"), before, candidate[key], (0.10, 0.15, 0.25)
        ):
            floor = 0.10 if key[2] == "GPU Frame" else 0.05
            limit = ref + max(floor, fraction * ref)
            if value > limit:
                print(f"{key} {label}: {value:.4f} ms exceeds {limit:.4f} ms")
                flags += 1
    for view, ref in memory.items():
        if allocations[view] > ref + 16 * 1024**2:
            print(f"{view}: device-local allocations grew by more than 16 MiB")
            flags += 1
    print(f"{flags} review flags")
    return int(bool(flags))


if __name__ == "__main__":
    raise SystemExit(main())
