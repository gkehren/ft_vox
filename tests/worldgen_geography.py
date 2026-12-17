"""Measure connected land and sea separately from per-biome fragmentation.

Pass one or more Worldgen Analyzer output directories generated with --csv.
Areas are sampled in km² at one metre per block. Window-edge components
contribute to observed maxima but never count as enclosed islands.
"""
import csv
import json
import statistics
import sys
from pathlib import Path


def _regions(mask, width, height):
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
        yield queue, boundary


def components(mask, width, height):
    for points, edge in _regions(mask, width, height):
        yield len(points), edge


def largest_extent(regions, step):
    """Side of the largest inscribed grid square in the largest observed region."""
    if not regions:
        return None
    points, edge = max(regions, key=lambda pair: (len(pair[0]), -min(pair[0])[0],
                                                -min(pair[0])[1]))
    # Each entry ends a full square of its class at its bottom right corner.
    sides = {}
    for x, z in sorted(points):
        sides[x, z] = 1 + min(sides.get((x-1, z), 0), sides.get((x, z-1), 0),
                              sides.get((x-1, z-1), 0))
    return {"width_km": max(sides.values()) * step / 1000, "edge": edge,
            "samples": len(points)}


def macro_summary(root):
    """Only the complete frozen macro population can yield a cohort summary."""
    from worldgen_analyzer import PROTOCOL_WINDOWS

    groups = {}
    version = None
    for spec in PROTOCOL_WINDOWS:
        if spec["preset"] != "macro":
            continue
        directory = root / spec["id"]
        report = json.loads((directory / "report.json").read_text(encoding="utf-8"))
        window = report["window"]
        size, step = spec["size"], spec["step"]
        cx, cz = spec["center"]
        expected = dict(preset="macro", seed=spec["seed"], width=size, height=size,
                        step_blocks=step, world_min_x=cx-size//2*step, world_min_z=cz-size//2*step)
        if any(window[key] != value for key, value in expected.items()):
            raise ValueError(f"{directory}: wrong macro window")
        if version is not None and report["generator_version"] != version:
            raise ValueError("mixed generator versions")
        version = report["generator_version"]
        result = measure(directory)
        groups.setdefault(spec["group"], {})[spec["id"]] = {
            kind: result[kind] for kind in ("land_extent", "sea_extent")}
    cohorts = {}
    for group, rows in groups.items():
        cohorts[group] = {}
        for kind, threshold in (("land_extent", 2.0), ("sea_extent", 1.5)):
            widths = [r[kind]["width_km"] for r in rows.values() if r[kind] is not None]
            cohorts[group][kind] = {
                "present": len(widths), "total": len(rows),
                "median_present_km": statistics.median(widths) if widths else None,
                "at_least_target": sum(w >= threshold for w in widths), "target_km": threshold}
    return {"generator_version": version, "windows": groups, "cohorts": cohorts}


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
    if len(sea_ids) != 3:
        raise ValueError(f"{directory} report is missing ocean biome definitions")
    known = {item["id"] for item in biomes.values()}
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
            if int(row["biome"]) not in known:
                raise ValueError(f"{directory}: unknown biome")
            (sea if int(row["biome"]) in sea_ids else land).add((x, z))
            regions.add(int(row["region_id"]))
            count += 1
    if count != expected or len(land) + len(sea) != expected:
        raise ValueError(f"{directory} has an incomplete sample grid")
    lands = list(_regions(land, width, height))
    seas = list(_regions(sea, width, height))
    parts = [(len(points), edge) for points, edge in lands]
    largest_land = max((n for n, _ in parts), default=0)
    return {
        "land_extent": largest_extent(lands, step),
        "sea_extent": largest_extent(seas, step),
        "seed": window["seed"],
        "land_pct": round(100 * len(land) / expected, 2),
        "sea_pct": round(100 * len(sea) / expected, 2),
        "largest_land_km2": round(largest_land * area, 2),
        "largest_land_share_pct": round(100 * largest_land / len(land), 2) if land else 0.0,
        "largest_sea_km2": round(max((len(points) for points, _ in seas), default=0) * area, 2),
        "islands_4_to_63_samples": sum(4 <= n < 64 and not edge for n, edge in parts),
        "islands_64_plus_samples": sum(n >= 64 and not edge for n, edge in parts),
        "provinces": len(regions - {0}),
    }


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--macro-summary":
        print(json.dumps(macro_summary(Path(sys.argv[2])), indent=2))
        sys.exit(0)
    for directory in sys.argv[1:]:
        print(json.dumps(measure(Path(directory))))
