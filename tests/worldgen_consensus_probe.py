"""WG-J3 offline sensitivity experiment; never writes labels into the generator.

Run test_terrain --analyze --preset macro --seed 42 --center 0 0 --size 256
--step 64 --out-dir out/42 --no-maps --csv, then
python3 tests/worldgen_consensus_probe.py out/42/samples.csv

One cell here spans the *sampling stride*, not one voxel. A macro singleton
can be a legitimate sub-64-block patch. This experiment is NOT gate evidence.
Before shipping, decide a generator version, evaluate the rule on canonical
voxel coordinates with a halo, regenerate both cohorts, and review diversity,
ordinary/rare coverage, borders and visual references against v11.
"""
import argparse
import csv
import json
import math
from collections import Counter
from pathlib import Path

# src/utils.hpp BiomeType v11. Preserve water, beaches and all six rare labels.
OCEAN = {0, 4, 30}
PROTECTED = OCEAN | {5, 11, 26, 3, 25, 27, 28, 29}


def load(path):
    grid = {}
    with path.open(newline="", encoding="utf-8") as stream:
        for row in csv.DictReader(stream):
            point = int(row["x"]), int(row["z"])
            label = int(row["biome"])
            if point in grid or not 0 <= label <= 30:
                raise ValueError("duplicate coordinate or unknown v11 biome")
            grid[point] = label
    axes = [sorted(set(axis)) for axis in zip(*grid)]
    if len(axes) != 2 or min(map(len, axes)) < 3 or math.prod(map(len, axes)) != len(grid):
        raise ValueError("expected a complete grid of at least 3x3")
    strides = {b - a for axis in axes for a, b in zip(axis, axis[1:])}
    if len(strides) != 1:
        raise ValueError("expected a uniform square sampling stride")
    return grid, strides.pop()


def adjacent(point, step):
    x, z = point
    return ((x - step, z), (x + step, z), (x, z - step), (x, z + step))


def candidate(grid, step):
    result = grid.copy()
    for point, label in grid.items():
        neighbors = [grid.get(p) for p in adjacent(point, step)]
        if label in PROTECTED or label in neighbors or None in neighbors:
            continue
        winner, votes = Counter(neighbors).most_common(1)[0]
        if votes >= 3 and winner not in PROTECTED:
            result[point] = winner
    return result


def metrics(grid, step):
    # WorldgenAnalyzer.cpp: 4-connected components, exclude ocean and censor
    # whole components touching the window edge (not just their edge cells).
    seen = set()
    interior = single = 0
    for point, label in grid.items():
        if point in seen or label in OCEAN:
            continue
        queue = [point]
        seen.add(point)
        edge = False
        for cell in queue:
            for neighbor in adjacent(cell, step):
                if neighbor not in grid:
                    edge = True
                elif grid[neighbor] == label and neighbor not in seen:
                    queue.append(neighbor)
                    seen.add(neighbor)
        if not edge:
            interior += 1
            single += len(queue) == 1
    shares = {k: v / len(grid) for k, v in Counter(grid.values()).items()}
    return dict(interior=interior, single=single,
                fraction=single / interior if interior else None,
                effective=math.exp(-sum(p * math.log(p) for p in shares.values())),
                coverage_pct={k: 100 * v for k, v in shares.items()})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("samples", type=Path)
    args = parser.parse_args()
    source, stride = load(args.samples)
    proposal = candidate(source, stride)
    print(json.dumps(dict(samples=str(args.samples), step=stride,
                          experiment="sample-grid only; not generator evidence",
                          changed=sum(v != proposal[k] for k, v in source.items()),
                          before=metrics(source, stride), after=metrics(proposal, stride)),
                     indent=2, sort_keys=True))
