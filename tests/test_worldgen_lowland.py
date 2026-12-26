"""WG-J9: independently recompute exact Plains slopes from the analyzer CSV."""
import csv
import json
import os
from pathlib import Path
from statistics import median_low
import subprocess
import sys
import tempfile


def slopes(path: Path, size: int, plains_id: int) -> list[int]:
    heights, biomes = [], []
    with path.open(newline="", encoding="utf-8") as samples:
        rows = csv.reader(samples)
        header = next(rows)
        height = header.index("post_erosion_height")
        biome = header.index("biome")
        for row in rows:
            heights.append(int(row[height]))
            biomes.append(int(row[biome]))
    if len(heights) != size * size:
        raise ValueError("incomplete sample grid")
    return [max(abs(heights[i] - heights[i + d]) for d in (-1, 1, -size, size))
            for i in range(size, size * (size - 1))
            if 0 < i % size < size - 1 and biomes[i] == plains_id]


def measure(terrain: Path) -> bool:
    timeout_s = float(os.environ.get("FT_VOX_SUBPROCESS_TIMEOUT_S", "600"))
    fixture = Path(__file__).parent / "fixtures/worldgen-v4-baseline.json"
    windows = json.loads(fixture.read_text(encoding="utf-8"))["windows"]
    pooled = []
    for name, reference in windows.items():
        w = reference["window"]
        if w["step_blocks"] != 1:
            continue
        with tempfile.TemporaryDirectory() as output:
            subprocess.run([str(terrain.resolve()), "--analyze", "--seed", str(w["seed"]),
                            "--center", str(w["center_x"]), str(w["center_z"]),
                            "--size", str(w["width"]), "--step", "1", "--no-maps",
                            "--csv", "--out-dir", output],
                           check=True, stdout=subprocess.DEVNULL, timeout=timeout_s)
            report = json.loads((Path(output) / "report.json").read_text(encoding="utf-8"))
            values = slopes(Path(output) / "samples.csv", w["width"], report["biomes"]["Plains"]["id"])
        result = report["relief"]["plains_slope_max_delta_step1"]
        if not values:
            if result is not None or reference["biomes"]["Plains"]["samples"] > 0:
                raise ValueError(f"{name}: unexpected empty Plains population")
            print(f"{name}: n=0, unavailable")
            continue
        if result is None or result["count"] != len(values) or result["p50"] != median_low(values):
            raise ValueError(f"{name}: analyzer and CSV disagree")
        print(f"{name}: n={len(values)}, p50={result['p50']}")
        pooled.extend(values)
    if not pooled:
        raise ValueError("R17 not measurable: zero Plains centers")
    print(f"R17: n={len(pooled)}, p50={median_low(pooled)} blocks/block (target <= 0.5)")
    return median_low(pooled) <= 0.5


if __name__ == "__main__":
    sys.exit(0 if measure(Path(sys.argv[1])) else 1)
