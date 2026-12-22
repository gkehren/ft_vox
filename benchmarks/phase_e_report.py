#!/usr/bin/env python3
"""Aggregate paired Phase E rendering-baseline captures into a summary CSV.

Reads paired `<prefix>-before-<tag>` and `<prefix>-after-<tag>` directories
produced by `ft_vox_visual_tests --rendering-baseline`, validates that each
pair's `baseline_manifest.json` matches on hardware, build, pack, workload and
view metadata, and writes the paired CSV used by docs/rendering-atmosphere.md.
"""

from __future__ import annotations

import argparse
import collections
import csv
import json
import statistics
import sys
from pathlib import Path

MANIFEST_MATCH_KEYS = (
    "schema",
    "intervals",
    "matrix",
    "build",
    "gpu",
    "driver",
    "vendor",
    "device",
    "format",
    "extent",
    "validation",
    "generator",
    "pack_crc32",
    "submission",
    "present",
    "percentile",
    "warmup",
    "samples",
    "compiler",
    "compiler_version",
    "flags",
)
# Keys that historical Phase E manifests may omit; when present on either side
# they must match identically.
MANIFEST_REQUIRED_KEYS = (
    "gpu",
    "driver",
    "extent",
    "pack_crc32",
    "warmup",
    "samples",
    "compiler_version",
    "flags",
)
VIEW_MATCH_KEYS = (
    "scene",
    "tier",
    "fixture",
    "eye",
    "yaw",
    "pitch",
    "fov",
    "seed",
    "radius",
    "time",
    "day",
    "exposure",
    "fog",
    "underwater",
    "graphics",
    "distance",
    "resident_chunks",
    "shadow_chunks",
    "opaque_chunks",
    "opaque_draws",
    "water_draws",
    "opaque_indices",
    "water_indices",
)
VIEW_REQUIRED_KEYS = (
    "scene",
    "tier",
    "fixture",
    "eye",
    "yaw",
    "pitch",
    "seed",
    "time",
    "day",
    "underwater",
    "graphics",
    "distance",
    "water_draws",
    "opaque_indices",
)
_MISSING = object()
ROW_MATCH_KEYS = ("width", "height", "scene", "tier", "metric", "n")
CSV_HEADER = (
    "width,height,scene,tier,pair,metric,samples,"
    "phase_d_p50_ms,phase_d_p95_ms,phase_d_p99_ms,"
    "phase_e_p50_ms,phase_e_p95_ms,phase_e_p99_ms,"
    "phase_d_local_bytes,phase_e_local_bytes"
).split(",")


def load_side(directory: Path) -> tuple[dict, list[dict]]:
    manifest_path = directory / "baseline_manifest.json"
    csv_path = directory / "baseline.csv"
    if not manifest_path.is_file():
        raise FileNotFoundError(f"missing manifest: {manifest_path}")
    if not csv_path.is_file():
        raise FileNotFoundError(f"missing CSV: {csv_path}")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    with csv_path.open(encoding="utf-8", newline="") as handle:
        rows = list(csv.DictReader(handle))
    return manifest, rows


def collect_pair(root: Path, prefix: str, suffix: str, pair_index: int) -> list[list]:
    before_meta, before_rows = load_side(root / f"{prefix}-before-{suffix}")
    after_meta, after_rows = load_side(root / f"{prefix}-after-{suffix}")
    for key in MANIFEST_MATCH_KEYS:
        left = before_meta.get(key, _MISSING)
        right = after_meta.get(key, _MISSING)
        if key in MANIFEST_REQUIRED_KEYS and (left is _MISSING or right is _MISSING):
            raise ValueError(f"{suffix}: missing required manifest key {key}")
        if left != right:
            raise ValueError(f"{suffix}: manifest mismatch on {key}: {left!r} != {right!r}")
    for left_view, right_view in zip(before_meta["views"], after_meta["views"], strict=True):
        for key in VIEW_MATCH_KEYS:
            left = left_view.get(key, _MISSING)
            right = right_view.get(key, _MISSING)
            if key in VIEW_REQUIRED_KEYS and (left is _MISSING or right is _MISSING):
                raise ValueError(f"{suffix}: missing required view key {key}")
            if left != right:
                raise ValueError(f"{suffix}: view mismatch on {key}: {left!r} != {right!r}")
    out = []
    for left, right in zip(before_rows, after_rows, strict=True):
        if any(left[k] != right[k] for k in ROW_MATCH_KEYS):
            raise ValueError(f"{suffix}: CSV row mismatch: {left} vs {right}")
        out.append([
            left["width"],
            left["height"],
            left["scene"],
            left["tier"],
            pair_index,
            left["metric"],
            left["n"],
            *(row[k] for row in (left, right) for k in ("p50", "p95", "p99")),
            left["local_bytes"],
            right["local_bytes"],
        ])
    return out


def summarize(rows: list[list]) -> None:
    groups: dict[tuple[str, str, str], list[list[float]]] = collections.defaultdict(list)
    for row in rows:
        if int(row[4]) != 0:
            groups[(row[2], row[3], row[5])].append([float(v) for v in row[7:13]])
    if not groups:
        return
    flags = []
    for key, group in sorted(groups.items()):
        med = [statistics.median(col) for col in zip(*group)]
        floor = 0.1 if key[2] == "GPU Frame" else 0.05
        for idx, pct in enumerate((0.10, 0.15, 0.25)):
            margin = max(floor, pct * med[idx])
            if med[idx + 3] - med[idx] > margin:
                flags.append((key, ("p50", "p95", "p99")[idx], med[idx], med[idx + 3], margin))
    print(f"repeat scope flags (pairs 1+): {len(flags)}")
    for (scene, tier, metric), pct_name, before, after, margin in flags:
        print(f"  FLAG {scene} tier={tier} {metric} {pct_name}: {before:.4f} -> {after:.4f} ({after - before:+.4f} vs {margin:.4f})")


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path("build"), help="Directory holding capture folders")
    parser.add_argument("--prefix", default="354", help="Capture folder prefix (default: 354)")
    parser.add_argument("--pair0", nargs="*", default=["1080", "1440", "wide"], help="Pair-0 suffixes")
    parser.add_argument("--repeats", type=int, default=3, help="Number of repeat pairs r1..rN")
    parser.add_argument("--out", type=Path, default=Path("benchmarks/results/rendering-phase-e.csv"))
    args = parser.parse_args(argv)

    if args.repeats < 0:
        print("ERROR: --repeats must be >= 0", file=sys.stderr)
        return 1

    requested: list[tuple[str, int]] = [(s, 0) for s in args.pair0] + [
        (f"r{i}", i) for i in range(1, args.repeats + 1)
    ]
    if not requested:
        print("ERROR: no capture pairs requested", file=sys.stderr)
        return 1

    rows: list[list] = []
    try:
        for suffix, pair_index in requested:
            rows.extend(collect_pair(args.root, args.prefix, suffix, pair_index))
    except (FileNotFoundError, ValueError, KeyError, json.JSONDecodeError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    if not rows:
        print("ERROR: capture set produced zero rows; refusing to write header-only CSV", file=sys.stderr)
        return 1

    args.out.parent.mkdir(parents=True, exist_ok=True)
    with args.out.open("w", encoding="utf-8", newline="") as handle:
        writer = csv.writer(handle, lineterminator="\n")
        writer.writerow(CSV_HEADER)
        writer.writerows(rows)

    max_alloc = max((int(r[-1]) - int(r[-2]) for r in rows), default=0)
    print(f"wrote {len(rows)} rows to {args.out} (max_alloc_delta={max_alloc})")
    summarize(rows)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
