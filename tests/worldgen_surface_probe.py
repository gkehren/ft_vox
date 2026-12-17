"""WG-J1: offline shape and prop masks, NOT generator changes or a visual pass.

test_terrain --analyze --preset macro --seed 1337 --center 7504 -3408 --size 128 --step 1 --out-dir out/coast --no-maps --csv
python3 tests/worldgen_surface_probe.py out/coast > coast-candidate.csv

Use 1 block of halo; output only the interior. Heights are post-erosion
proxies, not final decorated voxels. Prop retention is a multiplier on existing
non-gameplay rock/soil candidates, not a count of actual placements. CSV lacks
surface materials: biome proxies must become material checks before integration.
Revisit the four surface-relative waypoints, including the wet 4217 origin,
plus s1337_rocky_coast and s42_badlands_cliff with identical poses. Review
cliffs, water, snow and seams before any version or reference decision.
"""
import argparse
import csv
import json
import sys
from pathlib import Path


def field(seed, x, z):
    """World-anchored value noise, one lattice point per six blocks."""
    def value(i, j):
        h = (seed ^ (i * 73856093) ^ (j * 19349663)) & 0xffffffff
        h = ((h ^ (h >> 16)) * 0x45d9f3b) & 0xffffffff
        return (h ^ (h >> 16)) / 4294967296

    i, u = divmod(x, 6)
    j, v = divmod(z, 6)
    a = (6 - u) * value(i, j) + u * value(i + 1, j)
    b = (6 - u) * value(i, j + 1) + u * value(i + 1, j + 1)
    return ((6 - v) * a + v * b) / 36


def proposal(seed, x, z, center, neighbors):
    h, biome, water = center
    if water or any(n[2] for n in neighbors):
        return h, 1.0
    low = min(n[0] for n in neighbors)
    high = max(n[0] for n in neighbors)
    noise = field(seed, x, z)
    # Only recede a dry, straight, one-block lip. Never cut peaks or
    # deepen an uphill edge. Read all four neighbors from the frozen source.
    shape = (biome in {5, 6, 12, 13, 18} and h > 65 and
             low == h - 1 and high == h and sum(n[0] < h for n in neighbors) == 1)
    target = h - int(shape and noise > 0.6)
    if biome not in {1, 2, 3, 5, 12, 15, 17, 25}:
        return target, 1.0
    # Favor rock clusters on broken ground over even scatter on exposed flats.
    exposure = min(1.0, (high - low) / 3)
    return target, (0.15 + 0.8 * exposure) * (0.25 + 0.75 * noise)


def emit(directory, stream):
    report = json.loads((directory / "report.json").read_text(encoding="utf-8"))
    w = report["window"]
    if report["generator_version"] != 11 or w["step_blocks"] != 1:
        raise ValueError("expected a v11 step-1 window")
    grid = {}
    with (directory / "samples.csv").open(newline="", encoding="utf-8") as source:
        for row in csv.DictReader(source):
            point = int(row["x"]), int(row["z"])
            if point in grid:
                raise ValueError("duplicate coordinate")
            grid[point] = int(row["post_erosion_height"]), int(row["biome"]), int(row["water_level"])
    xmin, zmin = w["world_min_x"], w["world_min_z"]
    width, height = w["width"], w["height"]
    if (min(width, height) < 3 or len(grid) != width * height or
            any(not (xmin <= x < xmin + width and zmin <= z < zmin + height) for x, z in grid)):
        raise ValueError("incomplete or misaligned window")
    writer = csv.writer(stream)
    writer.writerow(["x", "z", "biome", "height", "candidate_height", "prop_retention"])
    for z in range(zmin + 1, zmin + height - 1):
        for x in range(xmin + 1, xmin + width - 1):
            center = grid[x, z]
            neighbors = (grid[x-1, z], grid[x+1, z], grid[x, z-1], grid[x, z+1])
            writer.writerow([x, z, center[1], center[0], *proposal(w["seed"], x, z, center, neighbors)])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    emit(parser.parse_args().directory, sys.stdout)
