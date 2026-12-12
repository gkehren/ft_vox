"""Measure connected land and sea separately from per-biome fragmentation.

Pass one or more Worldgen Analyzer output directories generated with --csv.
Areas are sampled in km² at one metre per block. Window-edge components
contribute to observed maxima but never count as enclosed islands.
"""
import csv
import json
import sys
from pathlib import Path


def components(mask, width, height):
    remaining = set(mask)
    while remaining:
        queue = [remaining.pop()]
        boundary = False
        for x, z in queue:
            boundary |= x in (0, width - 1) or z in (0, height - 1)
            for point in ((x - 1, z), (x + 1, z), (x, z - 1), (x, z + 1)):
                if point in remaining:
                    remaining.remove(point)
                    queue.append(point)
        yield len(queue), boundary


def measure(directory):
    report = json.loads((directory / "report.json").read_text(encoding="utf-8"))
    window = report["window"]
    width, height = int(window["width"]), int(window["height"])
    step = int(window["step_blocks"])
    if width <= 0 or height <= 0 or step <= 0:
        raise ValueError(f"{directory} has invalid window dimensions or step")
    area = step ** 2 / 1_000_000
    biomes = report.get("biomes", {})
    sea_ids = {biomes[name]["id"] for name in
               ("Ocean", "Frozen Ocean", "Coral Reef") if name in biomes}
    if not sea_ids:
        raise ValueError(f"{directory} report is missing ocean biome definitions")
    land, sea, regions = set(), set(), set()
    expected = width * height
    with (directory / "samples.csv").open(newline="", encoding="utf-8") as source:
        reader = csv.DictReader(source)
        required = {"x", "z", "biome", "region_id"}
        if not reader.fieldnames or not required.issubset(reader.fieldnames):
            raise ValueError(f"{directory} samples.csv is missing required columns")
        count = 0
        for i, row in enumerate(reader):
            if i >= expected:
                raise ValueError(f"{directory} has extra sample rows beyond {expected}")
            x, z = i % width, i // width
            if (int(row["x"]) != window["world_min_x"] + step * x or
                    int(row["z"]) != window["world_min_z"] + step * z):
                raise ValueError(f"{directory} has an inconsistent sample grid")
            (sea if int(row["biome"]) in sea_ids else land).add((x, z))
            regions.add(int(row["region_id"]))
            count += 1
    if count != expected or len(land) + len(sea) != expected:
        raise ValueError(f"{directory} has an incomplete sample grid")
    parts = list(components(land, width, height))
    largest_land = max((n for n, _ in parts), default=0)
    return {
        "seed": window["seed"],
        "land_pct": round(100 * len(land) / expected, 2),
        "sea_pct": round(100 * len(sea) / expected, 2),
        "largest_land_km2": round(largest_land * area, 2),
        "largest_land_share_pct": round(100 * largest_land / len(land), 2) if land else 0.0,
        "largest_sea_km2": round(max((n for n, _ in components(sea, width, height)), default=0) * area, 2),
        "islands_4_to_63_samples": sum(4 <= n < 64 and not edge for n, edge in parts),
        "islands_64_plus_samples": sum(n >= 64 and not edge for n, edge in parts),
        "provinces": len(regions - {0}),
    }


if __name__ == "__main__":
    for directory in sys.argv[1:]:
        print(json.dumps(measure(Path(directory))))
