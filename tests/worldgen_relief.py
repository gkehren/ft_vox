"""Measure a square Worldgen Analyzer samples.csv in world blocks (Phase C)."""
import argparse
import csv
import json
import math
from pathlib import Path


def summit_and_span(heights, n, threshold=130):
    """Flood high to low, keeping root a on ties (stable row-major flood,
    west/east/north/south neighbors). Equal peaks contribute once at merger.
    """
    parent = [-1] * len(heights)
    bounds = [[i % n, i // n, i % n, i // n] for i in range(len(heights))]
    prominence = span = 0

    def root(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    for i in sorted(range(len(heights)), key=heights.__getitem__, reverse=True):
        parent[i] = i
        level = heights[i]
        for j in (i - 1, i + 1, i - n, i + n):
            if not 0 <= j < len(heights) or parent[j] < 0:
                continue
            if abs(j % n - i % n) + abs(j // n - i // n) != 1:
                continue
            a, b = root(i), root(j)
            if a == b:
                continue
            if heights[a] < heights[b]:
                a, b = b, a
            prominence = max(prominence, heights[b] - level)
            parent[b] = a
            if level >= threshold:
                x, z, u, v = bounds[a]
                l, t, r, bottom = bounds[b]
                x, z, u, v = min(x, l), min(z, t), max(u, r), max(v, bottom)
                bounds[a] = [x, z, u, v]
                span = max(span, u - x, v - z)
    return prominence, span


def measure(path):
    with path.open(newline="") as stream:
        rows = csv.DictReader(stream)
        data = [(int(r["x"]), int(r["z"]), int(r["post_erosion_height"])) for r in rows]
    n = math.isqrt(len(data))
    if n < 32 or n * n != len(data):
        raise ValueError("expected a square grid at least 32 pixels wide")
    x, z, _ = data[0]
    step = data[1][0] - x
    if step <= 0 or any((u, v) != (x + i % n * step, z + i // n * step)
                        for i, (u, v, _) in enumerate(data)):
        raise ValueError("expected a regular, row-major block grid")
    heights = [h for _, _, h in data]
    prominence, span = summit_and_span(heights, n)
    slopes, depths, relief = [], [], []
    radius = 8
    for v in range(n):
        for u in range(n):
            i = v * n + u
            h = heights[i]
            if u + 1 < n and v + 1 < n:
                slopes.append(max(abs(h - heights[i + 1]), abs(h - heights[i + n])) / step)
            if radius <= min(u, v) and max(u, v) < n - radius:
                depths.append(max(0, max(min(heights[i - d], heights[i + d]) - h
                                         for d in (radius, radius * n))))
            if u % 32 == v % 32 == 0 and max(u, v) + 32 <= n:
                tile = [heights[i + a + b * n] for b in range(32) for a in range(32)]
                relief.append(max(tile) - min(tile))

    def p95(values):
        return sorted(values)[math.ceil(len(values) * 0.95) - 1]

    return dict(step=step, relief95=p95(relief), prominence=prominence,
                span=span * step, slope95=p95(slopes), valley95=p95(depths),
                steep_pct=round(100 * sum(s > 2 for s in slopes) / len(slopes), 3),
                peak=max(heights))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=Path, nargs="+")
    for filename in parser.parse_args().csv:
        print(json.dumps({"file": str(filename), **measure(filename)}))
