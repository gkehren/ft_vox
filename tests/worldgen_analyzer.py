#!/usr/bin/env python3
"""Multi-scale Worldgen Analyzer orchestration, contact-sheet packer, and A/B comparator.

Stdlib-only (no third-party packages). Drives `test_terrain --analyze` and
`test_terrain --analyze-perf` over the Epic #338 fixed + held-out seed sets and
multi-scale geographic windows, aggregates machine-readable baselines, packs
compact zlib-compressed contact sheets for visual review, and compares two
baseline summaries (e.g., v3 baseline vs Phase B-J candidates).

Usage:
    python tests/worldgen_analyzer.py baseline --exe build/tests/Release/test_terrain.exe --out-dir out/v3
    python tests/worldgen_analyzer.py compare tests/fixtures/worldgen-v3-baseline.json out/v4/baseline_summary.json
    python tests/worldgen_analyzer.py pack-sheet out/v3/macro/seed_1337_0_0 docs/images/worldgen-v3-baseline/macro_1337.png
"""

from __future__ import annotations

import argparse
import json
import math
import statistics
import struct
import subprocess
import sys
import zlib
from pathlib import Path
from typing import Any


# ---------------------------------------------------------------------------
# Epic #338 Reference Seed & Window Protocol (issue #339)
# ---------------------------------------------------------------------------

FIXED_SEEDS = [1337, 42, 4217, 863251, 9001]
HELD_OUT_SEEDS = [202607, 733199, -54321]

PROTOCOL_WINDOWS: list[dict[str, Any]] = [
    # Macro continental views: 256x256 @ step 64 -> 16,384 x 16,384 blocks (268.4 km^2)
    *[
        {
            "id": f"macro_s{s}_origin",
            "group": "fixed",
            "preset": "macro",
            "seed": s,
            "center": [0, 0],
            "size": 256,
            "step": 64,
            "chunks": 12,
            "chunk_stride": 31,
        }
        for s in FIXED_SEEDS
    ],
    *[
        {
            "id": f"macro_s{s}_origin",
            "group": "held_out",
            "preset": "macro",
            "seed": s,
            "center": [0, 0],
            "size": 256,
            "step": 64,
            "chunks": 12,
            "chunk_stride": 31,
        }
        for s in HELD_OUT_SEEDS
    ],
    {
        "id": "macro_s1337_neg_quadrant",
        "group": "fixed_extra",
        "preset": "macro",
        "seed": 1337,
        "center": [-12288, -12288],
        "size": 256,
        "step": 64,
        "chunks": 0,
        "chunk_stride": 1,
    },
    # Regional landform/watershed views: 256x256 @ step 8 -> 2,048 x 2,048 blocks (4.19 km^2)
    *[
        {
            "id": f"regional_s{s}_origin",
            "group": "fixed",
            "preset": "regional",
            "seed": s,
            "center": [0, 0],
            "size": 256,
            "step": 8,
            "chunks": 0,
            "chunk_stride": 1,
        }
        for s in FIXED_SEEDS
    ],
    *[
        {
            "id": f"regional_s{s}_origin",
            "group": "held_out",
            "preset": "regional",
            "seed": s,
            "center": [0, 0],
            "size": 256,
            "step": 8,
            "chunks": 0,
            "chunk_stride": 1,
        }
        for s in HELD_OUT_SEEDS
    ],
    {
        "id": "regional_s1337_river_confluence",
        "group": "fixed_extra",
        "preset": "regional",
        "seed": 1337,
        "center": [512, -256],
        "size": 256,
        "step": 8,
        "chunks": 0,
        "chunk_stride": 1,
    },
    {
        "id": "regional_s1337_river_mouth",
        "group": "fixed_extra",
        "preset": "regional",
        "seed": 1337,
        "center": [-2048, -1536],
        "size": 256,
        "step": 8,
        "chunks": 0,
        "chunk_stride": 1,
    },
    {
        "id": "regional_s863251_west_highlands",
        "group": "fixed_extra",
        "preset": "regional",
        "seed": 863251,
        "center": [-3072, 2048],
        "size": 256,
        "step": 8,
        "chunks": 0,
        "chunk_stride": 1,
    },
    {
        "id": "regional_s42_southeast",
        "group": "fixed_extra",
        "preset": "regional",
        "seed": 42,
        "center": [2560, -2560],
        "size": 256,
        "step": 8,
        "chunks": 0,
        "chunk_stride": 1,
    },
    # Local dense exact-block views: 256x256 @ step 1 -> 256 x 256 blocks (0.0655 km^2)
    {
        "id": "local_s1337_river_steps",
        "group": "fixed",
        "preset": "local",
        "seed": 1337,
        "center": [464, -224],
        "size": 256,
        "step": 1,
        "chunks": 8,
        "chunk_stride": 1,
    },
    {
        "id": "local_s1337_river_mouth",
        "group": "fixed",
        "preset": "local",
        "seed": 1337,
        "center": [-2204, -1594],
        "size": 256,
        "step": 1,
        "chunks": 0,
        "chunk_stride": 1,
    },
    {
        "id": "local_s1337_river_lake",
        "group": "fixed",
        "preset": "local",
        "seed": 1337,
        "center": [45, 78],
        "size": 256,
        "step": 1,
        "chunks": 0,
        "chunk_stride": 1,
    },
    {
        "id": "local_s42_origin",
        "group": "fixed",
        "preset": "local",
        "seed": 42,
        "center": [0, 0],
        "size": 256,
        "step": 1,
        "chunks": 8,
        "chunk_stride": 1,
    },
    {
        "id": "local_s4217_origin",
        "group": "fixed",
        "preset": "local",
        "seed": 4217,
        "center": [0, 0],
        "size": 256,
        "step": 1,
        "chunks": 0,
        "chunk_stride": 1,
    },
    {
        "id": "local_s863251_origin",
        "group": "fixed",
        "preset": "local",
        "seed": 863251,
        "center": [0, 0],
        "size": 256,
        "step": 1,
        "chunks": 0,
        "chunk_stride": 1,
    },
    {
        "id": "local_s202607_origin",
        "group": "held_out",
        "preset": "local",
        "seed": 202607,
        "center": [0, 0],
        "size": 256,
        "step": 1,
        "chunks": 8,
        "chunk_stride": 1,
    },
]

PERF_SEEDS = [1337, 42, 863251]


# ---------------------------------------------------------------------------
# Minimal stdlib RGB PNG reader/writer + crisp 3x5 bitmap font for labels
# ---------------------------------------------------------------------------

FONT_3X5: dict[str, list[str]] = {
    "A": ["010", "101", "111", "101", "101"],
    "B": ["110", "101", "110", "101", "110"],
    "C": ["011", "100", "100", "100", "011"],
    "D": ["110", "101", "101", "101", "110"],
    "E": ["111", "100", "110", "100", "111"],
    "F": ["111", "100", "110", "100", "100"],
    "G": ["011", "100", "101", "101", "011"],
    "H": ["101", "101", "111", "101", "101"],
    "I": ["111", "010", "010", "010", "111"],
    "J": ["001", "001", "001", "101", "010"],
    "K": ["101", "101", "110", "101", "101"],
    "L": ["100", "100", "100", "100", "111"],
    "M": ["101", "111", "111", "101", "101"],
    "N": ["110", "101", "101", "101", "101"],
    "O": ["010", "101", "101", "101", "010"],
    "P": ["110", "101", "110", "100", "100"],
    "Q": ["010", "101", "101", "111", "011"],
    "R": ["110", "101", "110", "101", "101"],
    "S": ["011", "100", "010", "001", "110"],
    "T": ["111", "010", "010", "010", "010"],
    "U": ["101", "101", "101", "101", "111"],
    "V": ["101", "101", "101", "101", "010"],
    "W": ["101", "101", "111", "111", "101"],
    "X": ["101", "101", "010", "101", "101"],
    "Y": ["101", "101", "010", "010", "010"],
    "Z": ["111", "001", "010", "100", "111"],
    "0": ["111", "101", "101", "101", "111"],
    "1": ["010", "110", "010", "010", "111"],
    "2": ["110", "001", "010", "100", "111"],
    "3": ["110", "001", "010", "001", "110"],
    "4": ["101", "101", "111", "001", "001"],
    "5": ["111", "100", "110", "001", "110"],
    "6": ["011", "100", "111", "101", "111"],
    "7": ["111", "001", "010", "010", "010"],
    "8": ["111", "101", "111", "101", "111"],
    "9": ["111", "101", "111", "001", "110"],
    "-": ["000", "000", "111", "000", "000"],
    "_": ["000", "000", "000", "000", "111"],
    ":": ["000", "010", "000", "010", "000"],
    ".": ["000", "000", "000", "000", "010"],
    ",": ["000", "000", "000", "010", "100"],
    "=": ["000", "111", "000", "111", "000"],
    "/": ["001", "001", "010", "100", "100"],
    "(": ["010", "100", "100", "100", "010"],
    ")": ["010", "001", "001", "001", "010"],
    " ": ["000", "000", "000", "000", "000"],
}


def read_rgb_png(path: Path) -> tuple[int, int, bytearray]:
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"Not a PNG file: {path}")
    pos = 8
    width = height = 0
    color_type = 2
    idat_chunks: list[bytes] = []
    while pos < len(data):
        length = struct.unpack(">I", data[pos : pos + 4])[0]
        ctype = data[pos + 4 : pos + 8]
        payload = data[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            width, height, bit_depth, color_type = struct.unpack(">IIBB", payload[:10])
            if bit_depth != 8 or color_type not in (2, 6):
                raise ValueError(f"Unsupported PNG format ({bit_depth}, {color_type}) in {path}")
        elif ctype == b"IDAT":
            idat_chunks.append(payload)
        elif ctype == b"IEND":
            break
    raw = zlib.decompress(b"".join(idat_chunks))
    bpp = 3 if color_type == 2 else 4
    stride = width * bpp
    rgb = bytearray(width * height * 3)
    prev = bytearray(stride)
    idx = 0
    for y in range(height):
        filt = raw[idx]
        idx += 1
        row = bytearray(raw[idx : idx + stride])
        idx += stride
        if filt == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif filt == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif filt == 3:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif filt == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        prev = row
        dst_off = y * width * 3
        if bpp == 3:
            rgb[dst_off : dst_off + width * 3] = row
        else:
            for x in range(width):
                rgb[dst_off + x * 3 : dst_off + x * 3 + 3] = row[x * 4 : x * 4 + 3]
    return width, height, rgb


def write_rgb_png(path: Path, width: int, height: int, rgb: bytes | bytearray) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    raw = bytearray()
    row_bytes = width * 3
    for y in range(height):
        raw.append(0)
        raw.extend(rgb[y * row_bytes : (y + 1) * row_bytes])
    compressed = zlib.compress(bytes(raw), level=9)

    def chunk(ctype: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(ctype + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + ctype + payload + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", compressed) + chunk(b"IEND", b"")
    path.write_bytes(png)


def draw_text(
    rgb: bytearray, width: int, height: int, x0: int, y0: int, text: str,
    color: tuple[int, int, int] = (238, 242, 248), scale: int = 2
) -> None:
    x = x0
    for ch in text.upper():
        glyph = FONT_3X5.get(ch, FONT_3X5[" "])
        for gy, row in enumerate(glyph):
            for gx, bit in enumerate(row):
                if bit == "1":
                    for sy in range(scale):
                        for sx in range(scale):
                            px = x + gx * scale + sx
                            py = y0 + gy * scale + sy
                            if 0 <= px < width and 0 <= py < height:
                                off = (py * width + px) * 3
                                rgb[off] = color[0]
                                rgb[off + 1] = color[1]
                                rgb[off + 2] = color[2]
        x += 4 * scale


def pack_contact_sheet(window_dir: Path, out_png: Path, title: str | None = None) -> None:
    panels = [
        ("HEIGHT", "height.png"),
        ("SHADED RELIEF", "shaded_relief.png"),
        ("CONTINENTALITY", "continentality.png"),
        ("CLIMATE (T X H)", "climate.png"),
        ("BIOME", "biome.png"),
        ("RELIEF PROFILE", "relief_profile.png"),
        ("DRAINAGE", "drainage.png"),
    ]
    loaded = []
    tile_w = tile_h = 0
    for label, fname in panels:
        p = window_dir / fname
        if not p.exists():
            raise FileNotFoundError(f"Missing expected map {p}")
        w, h, data = read_rgb_png(p)
        tile_w, tile_h = w, h
        loaded.append((label, data))

    cols = 4
    rows = 2
    pad = 12
    label_h = 18
    header_h = 28 if title else 8
    sheet_w = pad + cols * (tile_w + pad)
    sheet_h = header_h + rows * (tile_h + label_h + pad) + pad
    canvas = bytearray([22, 26, 32] * (sheet_w * sheet_h))

    if title:
        draw_text(canvas, sheet_w, sheet_h, pad, 8, title, (240, 244, 250), scale=2)

    for idx, (label, data) in enumerate(loaded):
        col = idx % cols
        row = idx // cols
        ox = pad + col * (tile_w + pad)
        oy = header_h + row * (tile_h + label_h + pad)
        draw_text(canvas, sheet_w, sheet_h, ox, oy + 2, label, (195, 206, 220), scale=2)
        img_y0 = oy + label_h
        for y in range(tile_h):
            src_off = y * tile_w * 3
            dst_off = ((img_y0 + y) * sheet_w + ox) * 3
            canvas[dst_off : dst_off + tile_w * 3] = data[src_off : src_off + tile_w * 3]

    # Put compact legend/stats text in the 8th cell if report.json exists.
    report_path = window_dir / "report.json"
    if report_path.exists():
        rep = json.loads(report_path.read_text(encoding="utf-8"))
        ox = pad + 3 * (tile_w + pad)
        oy = header_h + 1 * (tile_h + label_h + pad)
        win = rep["window"]
        frag = rep["fragmentation"]
        rel = rep["relief"]
        hyd = rep["hydrology"]
        lines = [
            f"GEN V{rep['generator_version']} SEED {win['seed']}",
            f"PRESET {win['preset']} STEP {win['step_blocks']}",
            f"CENTER {win['center_x']},{win['center_z']}",
            f"LAND {hyd['rasterized_water']['land_pct']:.1f} OCEAN {hyd['rasterized_water']['ocean_pct']:.1f}",
            f"RIVER {hyd['rasterized_water']['river_pct']:.2f} ELEV {hyd['rasterized_water']['elevated_water_pct']:.2f}",
            f"COMP/KM2 {frag['terrestrial_components_per_km2']:.1f}",
            f"1-PX {frag['terrestrial_single_sample_fraction']*100:.1f} EDGE {frag['terrestrial_boundary_transition_rate']*100:.1f}",
            f"H P50/P99 {rel['height_land']['p50']:.0f}/{rel['height_land']['p99']:.0f}",
            f"SLOPE P95 {rel['slope_max_delta']['p95']:.2f}",
            f"CHAINS {hyd['drainage_graph_exact']['active_chains']} MAX {hyd['drainage_graph_exact']['chain_length_blocks']['max']:.0f}",
            f"OCEAN OUT {hyd['drainage_graph_exact']['chain_reaching_ocean_pct']:.1f}",
            f"INLAND LK {hyd['drainage_graph_exact']['inland_terminal_lakes']}",
        ]
        draw_text(canvas, sheet_w, sheet_h, ox, oy + 2, "METRICS SUMMARY", (225, 200, 130), scale=2)
        for li, line in enumerate(lines):
            draw_text(canvas, sheet_w, sheet_h, ox + 4, oy + label_h + 6 + li * 18, line, (215, 224, 236), scale=2)

    write_rgb_png(out_png, sheet_w, sheet_h, canvas)


# ---------------------------------------------------------------------------
# Baseline Runner & Aggregator
# ---------------------------------------------------------------------------

def aggregate_group(reports: list[dict[str, Any]]) -> dict[str, Any]:
    if not reports:
        return {}

    def med(vals: list[float]) -> float:
        return round(statistics.median(vals), 4) if vals else 0.0

    def mean(vals: list[float]) -> float:
        return round(statistics.fmean(vals), 4) if vals else 0.0

    def extract(path: tuple[str, ...]) -> list[float]:
        out = []
        for r in reports:
            cur: Any = r
            for k in path:
                cur = cur[k]
            out.append(float(cur))
        return out

    agg: dict[str, Any] = {
        "window_count": len(reports),
        "land_pct_median": med(extract(("hydrology", "rasterized_water", "land_pct"))),
        "ocean_pct_median": med(extract(("hydrology", "rasterized_water", "ocean_pct"))),
        "river_pct_median": med(extract(("hydrology", "rasterized_water", "river_pct"))),
        "elevated_water_pct_median": med(extract(("hydrology", "rasterized_water", "elevated_water_pct"))),
        "terrestrial_components_per_km2_median": med(extract(("fragmentation", "terrestrial_components_per_km2"))),
        "terrestrial_interior_area_p50_median": med(extract(("fragmentation", "terrestrial_interior_area_blocks2", "p50"))),
        "terrestrial_interior_area_p90_median": med(extract(("fragmentation", "terrestrial_interior_area_blocks2", "p90"))),
        "single_sample_fraction_median": med(extract(("fragmentation", "terrestrial_single_sample_fraction"))),
        "terrestrial_edge_rate_median": med(extract(("fragmentation", "terrestrial_boundary_transition_rate"))),
        "effective_biome_count_median": med(extract(("fragmentation", "effective_biome_count"))),
        "height_land_p50_median": med(extract(("relief", "height_land", "p50"))),
        "height_land_p95_median": med(extract(("relief", "height_land", "p95"))),
        "height_land_p99_median": med(extract(("relief", "height_land", "p99"))),
        "height_land_max_median": med(extract(("relief", "height_land", "max"))),
        "land_above_160_pct_median": med(extract(("relief", "land_above_160_pct"))),
        "local_relief_p95_median": med(extract(("relief", "local_relief_amplitude", "p95"))),
        "peaks_above_30_per_km2_median": med(extract(("relief", "peaks_above_30_per_km2"))),
        "slope_p95_median": med(extract(("relief", "slope_max_delta", "p95"))),
        "chain_len_p50_median": med(extract(("hydrology", "drainage_graph_exact", "chain_length_blocks", "p50"))),
        "chain_len_p90_median": med(extract(("hydrology", "drainage_graph_exact", "chain_length_blocks", "p90"))),
        "chain_len_max_median": med(extract(("hydrology", "drainage_graph_exact", "chain_length_blocks", "max"))),
        "chain_ocean_pct_median": med(extract(("hydrology", "drainage_graph_exact", "chain_reaching_ocean_pct"))),
        "inland_terminal_lakes_mean": mean(extract(("hydrology", "drainage_graph_exact", "inland_terminal_lakes"))),
        "confluences_mean": mean(extract(("hydrology", "drainage_graph_exact", "confluences"))),
    }

    # Flow saturation (fraction of active drainage nodes hitting the flow==6 cap).
    sat_ratios = []
    for r in reports:
        dg = r["hydrology"]["drainage_graph_exact"]
        hist = dg["flow_histogram"]
        active = max(1, dg["active_nodes"])
        sat_ratios.append(100.0 * hist[6] / active)
    agg["flow_cap6_pct_of_active_median"] = med(sat_ratios)

    # Exact voxel audit aggregates if present.
    voxel_reports = [r["voxel_audit_exact"] for r in reports if r["voxel_audit_exact"].get("enabled")]
    if voxel_reports:
        agg["voxel_audit_exact"] = {
            "runs": len(voxel_reports),
            "canopy_column_pct_median": med([v["vegetation"]["canopy_column_pct"] for v in voxel_reports]),
            "logs_per_chunk_median": med([v["vegetation"]["logs_per_chunk"] for v in voxel_reports]),
            "foliage_per_chunk_median": med([v["vegetation"]["foliage_per_chunk"] for v in voxel_reports]),
            "small_veg_per_chunk_median": med([v["vegetation"]["small_veg_per_chunk"] for v in voxel_reports]),
            "cave_air_pct_median": med([v["underground"]["cave_air_pct"] for v in voxel_reports]),
            "mean_abs_height_delta_median": med([v["surface_vs_post_erosion_height_delta"]["mean_abs"] for v in voxel_reports]),
        }
    return agg


def run_baseline(args: argparse.Namespace) -> int:
    exe = Path(args.exe).resolve()
    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    if not exe.exists():
        print(f"error: executable not found: {exe}", file=sys.stderr)
        return 2

    windows_out: dict[str, Any] = {}
    for w in PROTOCOL_WINDOWS:
        win_dir = out_dir / "windows" / w["id"]
        cmd = [
            str(exe),
            "--analyze",
            "--preset", w["preset"],
            "--seed", str(w["seed"]),
            "--center", str(w["center"][0]), str(w["center"][1]),
            "--size", str(w["size"]),
            "--step", str(w["step"]),
            "--out-dir", str(win_dir),
        ]
        if w["chunks"] > 0 and not args.skip_chunks:
            cmd += ["--chunks", str(w["chunks"]), "--chunk-stride", str(w["chunk_stride"])]
        if args.no_maps:
            cmd.append("--no-maps")
        if args.csv:
            cmd.append("--csv")

        print(f"[analyze] {w['id']} (seed={w['seed']} {w['preset']} step={w['step']} center={w['center']})")
        res = subprocess.run(cmd, capture_output=True, text=True, check=False)
        if res.returncode != 0:
            print(res.stderr, file=sys.stderr)
            return res.returncode
        report = json.loads((win_dir / "report.json").read_text(encoding="utf-8"))
        report["protocol_id"] = w["id"]
        report["protocol_group"] = w["group"]
        windows_out[w["id"]] = report

    perf_out: dict[str, Any] = {}
    if not args.skip_perf:
        for seed in PERF_SEEDS:
            pjson = out_dir / "perf" / f"perf_seed_{seed}.json"
            cmd = [
                str(exe),
                "--analyze-perf",
                "--seed", str(seed),
                "--chunk-grid", str(args.perf_chunk_grid),
                "--point-samples", str(args.perf_point_samples),
                "--map-iters", str(args.perf_map_iters),
                "--out-json", str(pjson),
            ]
            print(f"[perf] seed={seed}")
            res = subprocess.run(cmd, capture_output=True, text=True, check=False)
            if res.returncode != 0:
                print(res.stderr, file=sys.stderr)
                return res.returncode
            perf_out[str(seed)] = json.loads(pjson.read_text(encoding="utf-8"))

    # Group aggregates by preset x seed-split.
    aggregates: dict[str, Any] = {}
    for preset in ("macro", "regional", "local"):
        for group in ("fixed", "held_out"):
            subset = [
                r for r in windows_out.values()
                if r["window"]["preset"] == preset and r["protocol_group"] == group
            ]
            if subset:
                aggregates[f"{preset}_{group}"] = aggregate_group(subset)

    summary = {
        "schema_version": 1,
        "generator_version": next(iter(windows_out.values()))["generator_version"],
        "fixed_seeds": FIXED_SEEDS,
        "held_out_seeds": HELD_OUT_SEEDS,
        "aggregates": aggregates,
        "windows": windows_out,
        "perf": perf_out,
    }
    summary_path = out_dir / "baseline_summary.json"
    summary_path.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {summary_path}")
    return 0


# ---------------------------------------------------------------------------
# A/B Comparator (for Phases B-J vs v3 baseline)
# ---------------------------------------------------------------------------

def compare_baselines(args: argparse.Namespace) -> int:
    base = json.loads(Path(args.baseline).read_text(encoding="utf-8"))
    cand = json.loads(Path(args.candidate).read_text(encoding="utf-8"))

    lines = [
        f"# Worldgen A/B Comparison (v{base['generator_version']} -> v{cand['generator_version']})",
        "",
        "## Aggregate Geographic & Hydrology Deltas (Medians across seeds)",
        "",
        "| Bucket | Metric | Baseline | Candidate | Delta |",
        "|---|---|---:|---:|---:|",
    ]
    keys = [
        "land_pct_median",
        "river_pct_median",
        "elevated_water_pct_median",
        "terrestrial_components_per_km2_median",
        "terrestrial_interior_area_p50_median",
        "single_sample_fraction_median",
        "terrestrial_edge_rate_median",
        "effective_biome_count_median",
        "height_land_p50_median",
        "height_land_p95_median",
        "land_above_160_pct_median",
        "local_relief_p95_median",
        "peaks_above_30_per_km2_median",
        "slope_p95_median",
        "chain_len_p50_median",
        "chain_len_p90_median",
        "chain_ocean_pct_median",
        "flow_cap6_pct_of_active_median",
    ]
    for bucket, b_agg in base.get("aggregates", {}).items():
        c_agg = cand.get("aggregates", {}).get(bucket)
        if not c_agg:
            continue
        for k in keys:
            if k in b_agg and k in c_agg:
                bv, cv = float(b_agg[k]), float(c_agg[k])
                lines.append(f"| `{bucket}` | `{k}` | {bv:.3f} | {cv:.3f} | {cv - bv:+.3f} |")

    if base.get("perf") and cand.get("perf"):
        lines += [
            "",
            "## CPU Performance Deltas (p50 / p95 / p99)",
            "",
            "| Seed | Case | Base p50 | Cand p50 | Base p95 | Cand p95 | p95 Delta % |",
            "|---|---|---:|---:|---:|---:|---:|",
        ]
        for seed, bp in base["perf"].items():
            cp = cand["perf"].get(seed)
            if not cp:
                continue
            for cname, bcase in bp["cases"].items():
                ccase = cp["cases"].get(cname)
                if not ccase:
                    continue
                bp50 = bcase["stats"]["p50"]
                cp50 = ccase["stats"]["p50"]
                bp95 = bcase["stats"]["p95"]
                cp95 = ccase["stats"]["p95"]
                pct = ((cp95 - bp95) / bp95 * 100.0) if bp95 > 0 else 0.0
                lines.append(
                    f"| `{seed}` | `{cname}` | {bp50:.3f} | {cp50:.3f} | {bp95:.3f} | {cp95:.3f} | {pct:+.1f}% |"
                )

    report = "\n".join(lines) + "\n"
    if args.out:
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(report, encoding="utf-8")
        print(f"Wrote {out_path}")
    else:
        print(report)
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="ft_vox multi-scale Worldgen Analyzer CLI")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_base = sub.add_parser("baseline", help="Capture full multi-scale baseline + perf")
    p_base.add_argument("--exe", required=True, help="Path to test_terrain executable")
    p_base.add_argument("--out-dir", required=True, help="Output directory")
    p_base.add_argument("--no-maps", action="store_true", help="Skip PNG map export")
    p_base.add_argument("--csv", action="store_true", help="Also export per-sample CSVs")
    p_base.add_argument("--skip-chunks", action="store_true", help="Skip exact chunk voxel audits")
    p_base.add_argument("--skip-perf", action="store_true", help="Skip CPU perf benchmarks")
    p_base.add_argument("--perf-chunk-grid", type=int, default=16)
    p_base.add_argument("--perf-point-samples", type=int, default=2000)
    p_base.add_argument("--perf-map-iters", type=int, default=5)
    p_base.set_defaults(func=run_baseline)

    p_cmp = sub.add_parser("compare", help="Compare two baseline_summary.json files")
    p_cmp.add_argument("baseline", help="Reference baseline_summary.json")
    p_cmp.add_argument("candidate", help="Candidate baseline_summary.json")
    p_cmp.add_argument("--out", default="", help="Optional markdown output path")
    p_cmp.set_defaults(func=compare_baselines)

    p_sheet = sub.add_parser("pack-sheet", help="Pack 7 map layers into one compact PNG sheet")
    p_sheet.add_argument("window_dir", help="Analyzer window output dir")
    p_sheet.add_argument("out_png", help="Destination PNG path")
    p_sheet.add_argument("--title", default="", help="Header title text")
    p_sheet.set_defaults(
        func=lambda a: (pack_contact_sheet(Path(a.window_dir), Path(a.out_png), a.title or None), 0)[1]
    )

    args = parser.parse_args()
    return int(args.func(args))


if __name__ == "__main__":
    raise SystemExit(main())
