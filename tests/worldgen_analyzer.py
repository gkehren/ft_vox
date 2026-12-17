#!/usr/bin/env python3
"""Multi-scale Worldgen Analyzer orchestration, contact-sheet packer, and strict A/B comparator.

Stdlib-only (no third-party packages). Drives `test_terrain --analyze` and
`test_terrain --analyze-perf` over the Epic #338 fixed + held-out seed sets and
multi-scale geographic windows, aggregates machine-readable baselines (schema v2),
packs compact zlib-compressed contact sheets for visual review, and strictly
compares two baseline summaries (e.g., v3 baseline vs Phase B-J candidates).

Usage:
    python tests/worldgen_analyzer.py baseline --exe build/tests/Release/test_terrain.exe --out-dir out/v3
    python tests/worldgen_analyzer.py compare tests/fixtures/worldgen-v3-baseline.json out/v4/baseline_summary.json
    python tests/worldgen_analyzer.py compare base.json cand.json --allow-partial --out diff.md
    python tests/worldgen_analyzer.py targets out/v4/baseline_summary.json --out targets.md
    python tests/worldgen_analyzer.py pack-sheet out/v3/windows/macro_s1337_origin out/macro_1337.png
"""

from __future__ import annotations

import argparse
import datetime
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
# Schema & Protocol Constants (Diagnostic Schema v2, independent of generator version)
# ---------------------------------------------------------------------------

SUMMARY_SCHEMA_VERSION = 2
SUPPORTED_SUMMARY_SCHEMAS = {2}
SUPPORTED_WINDOW_SCHEMAS = {2, 3}  # v3 expands catchment bins and adds discharge classes.
SUPPORTED_PERF_SCHEMAS = {2}

FIXED_SEEDS = [1337, 42, 4217, 863251, 9001]
HELD_OUT_SEEDS = [202607, 733199, -54321]

PROTOCOL_WINDOWS: list[dict[str, Any]] = [
    # --- 28 Core Protocol Windows (preserved identically for cross-phase comparability) ---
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
    # --- 4 Supplementary Multi-Seed Hydrology Connectivity Windows (P3-01) ---
    {
        "id": "local_s42_confluence_supp",
        "group": "supplementary_hydrology",
        "preset": "local",
        "seed": 42,
        "center": [-594, -997],
        "size": 256,
        "step": 1,
        "chunks": 0,
        "chunk_stride": 1,
    },
    {
        "id": "local_s4217_confluence_supp",
        "group": "supplementary_hydrology",
        "preset": "local",
        "seed": 4217,
        "center": [759, -928],
        "size": 256,
        "step": 1,
        "chunks": 0,
        "chunk_stride": 1,
    },
    {
        "id": "local_s863251_confluence_supp",
        "group": "supplementary_hydrology",
        "preset": "local",
        "seed": 863251,
        "center": [-3079, 993],
        "size": 256,
        "step": 1,
        "chunks": 0,
        "chunk_stride": 1,
    },
    {
        "id": "local_s202607_confluence_supp",
        "group": "held_out_hydrology",
        "preset": "local",
        "seed": 202607,
        "center": [-998, -838],
        "size": 256,
        "step": 1,
        "chunks": 0,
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
    color: tuple[int, int, int] = (238, 242, 248), scale: int = 2,
    clip: tuple[int, int, int, int] | None = None,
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
                            if clip is not None and not (
                                clip[0] <= px < clip[0] + clip[2]
                                and clip[1] <= py < clip[1] + clip[3]
                            ):
                                continue
                            if 0 <= px < width and 0 <= py < height:
                                off = (py * width + px) * 3
                                rgb[off] = color[0]
                                rgb[off + 1] = color[1]
                                rgb[off + 2] = color[2]
        x += 4 * scale


CONTACT_SHEET_PAD = 12
CONTACT_SHEET_LABEL_H = 18
CONTACT_SHEET_METRIC_LINES = 12


def contact_sheet_layout(
    n_panels: int,
    tile_w: int,
    tile_h: int,
    has_title: bool = False,
    has_report: bool = False,
) -> dict[str, Any]:
    """Pure geometry of a contact sheet, so the packing itself can be tested.

    One cell is always kept free for the metrics panel: the column count rounds
    up for an odd layer count, which leaves the last cell of the second row
    unused. The panel needs `CONTACT_SHEET_METRIC_LINES` lines inside a map cell,
    so a tile too short to hold them is a hard error instead of silent clipping.
    """
    if n_panels < 1:
        raise ValueError("a contact sheet needs at least one map layer")
    pad = CONTACT_SHEET_PAD
    label_h = CONTACT_SHEET_LABEL_H
    header_h = 28 if has_title else 8
    cols = (n_panels + 2) // 2
    rows = max(2, (n_panels + cols - 1) // cols)
    cell_h = tile_h + label_h + pad
    sheet_w = pad + cols * (tile_w + pad)
    sheet_h = header_h + rows * cell_h + pad
    cells = [
        (pad + (idx % cols) * (tile_w + pad), header_h + (idx // cols) * cell_h)
        for idx in range(n_panels)
    ]
    metrics = None
    metrics_clip = None
    if has_report:
        metrics = (pad + (cols - 1) * (tile_w + pad), header_h + cell_h)
        metrics_clip = (metrics[0], metrics[1] + label_h, tile_w, tile_h)
        if metrics in cells:
            raise ValueError(
                f"contact sheet with {n_panels} layers would paint the metrics panel over a map"
            )
        needed = CONTACT_SHEET_METRIC_LINES * 18 + 6
        if needed > tile_h:
            raise ValueError(
                f"metrics panel needs {needed}px but the map cell is {tile_h}px tall"
            )
    return {
        "sheet_w": sheet_w,
        "sheet_h": sheet_h,
        "cols": cols,
        "rows": rows,
        "pad": pad,
        "label_h": label_h,
        "header_h": header_h,
        "cells": cells,
        "metrics": metrics,
        "metrics_clip": metrics_clip,
    }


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
    # Phases B/F/H added maps after Phase A fixed the original seven. They are
    # packed when present so a contact sheet reflects the whole v4 model
    # (Phase J / #348); older window directories keep the original layout.
    for label, fname in (
        ("PROVINCES", "provinces.png"),
        ("UPLIFT / FRAGMENT / SHELF", "geography.png"),
        ("GEOLOGY", "geology.png"),
        ("SURFACE MATERIALS", "materials.png"),
        ("FEATURES", "features.png"),
    ):
        if (window_dir / fname).exists():
            panels.append((label, fname))
    loaded = []
    tile_w = tile_h = 0
    for label, fname in panels:
        p = window_dir / fname
        if not p.exists():
            raise FileNotFoundError(f"Missing expected map {p}")
        w, h, data = read_rgb_png(p)
        tile_w, tile_h = w, h
        loaded.append((label, data))

    # Always leave one free cell for the metrics summary panel; see
    # `contact_sheet_layout` for the geometry and its invariants.
    has_report = (window_dir / "report.json").exists()
    layout = contact_sheet_layout(
        len(panels), tile_w, tile_h, has_title=bool(title), has_report=has_report
    )
    sheet_w, sheet_h = layout["sheet_w"], layout["sheet_h"]
    canvas = bytearray([22, 26, 32] * (sheet_w * sheet_h))

    if title:
        draw_text(canvas, sheet_w, sheet_h, layout["pad"], 8, title, (240, 244, 250), scale=2)

    for idx, (label, data) in enumerate(loaded):
        ox, oy = layout["cells"][idx]
        draw_text(canvas, sheet_w, sheet_h, ox, oy + 2, label, (195, 206, 220), scale=2)
        img_y0 = oy + layout["label_h"]
        for y in range(tile_h):
            src_off = y * tile_w * 3
            dst_off = ((img_y0 + y) * sheet_w + ox) * 3
            canvas[dst_off : dst_off + tile_w * 3] = data[src_off : src_off + tile_w * 3]

    report_path = window_dir / "report.json"
    if layout["metrics"] is not None:
        rep = json.loads(report_path.read_text(encoding="utf-8"))
        ox, oy = layout["metrics"]
        clip = layout["metrics_clip"]
        win = rep["window"]
        frag = rep["fragmentation"]
        rel = rep["relief"]
        hyd = rep["hydrology"]
        sat = hyd["drainage_graph_exact"]["active_flow_saturation"]
        sat_str = f"{sat['saturation_pct']:.1f}" if sat.get("defined") else "NA"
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
            f"ACT CAP6 {sat_str}",
        ]
        draw_text(canvas, sheet_w, sheet_h, ox, oy + 2, "METRICS SUMMARY", (225, 200, 130), scale=2)
        for li, line in enumerate(lines):
            draw_text(
                canvas, sheet_w, sheet_h, ox + 4, oy + layout["label_h"] + 6 + li * 18,
                line, (215, 224, 236), scale=2, clip=clip,
            )

    write_rgb_png(out_png, sheet_w, sheet_h, canvas)


# ---------------------------------------------------------------------------
# Baseline Runner & Aggregator
# ---------------------------------------------------------------------------

WATER_DISTRIBUTIONS = ("lake_area", "lake_depth", "excavation", "fill", "nominal_width_blocks")


def water_metrics(graph: dict[str, Any]) -> dict[str, float]:
    """Only emit measured populations. Keep caps in the metric identity."""
    result = {}
    sat = graph["active_flow_saturation"]
    if sat["defined"] and "flow_cap_value" in sat:
        result[f"catchment_at_{sat['flow_cap_value']}_pct"] = sat["saturation_pct"]
    if "discharge_cap" not in graph:
        return result
    cap = graph["discharge_cap"]
    if graph["active_nodes"]:
        result[f"discharge_at_{cap}_pct"] = 100 * graph["discharge_histogram"][cap] / graph["active_nodes"]
    if graph["active_chains"] and graph.get("chains_to_unmeasured_lake", 0) == 0:
        result["connected_lake_ge_2000_pct"] = 100 * graph["chains_to_connected_lake_ge_2000"] / graph["active_chains"]
    for i, count in enumerate(graph["links_by_order"], 1):
        result[f"order_{i}_links"] = count
    result["open_tarns"] = graph["open_tarns"]
    for key in WATER_DISTRIBUTIONS:
        if graph[key]["count"]:
            for q in ("p50", "p90", "p99", "max"):
                result[f"{key}_{q}"] = graph[key][q]
    return result


def aggregate_group(reports: list[dict[str, Any]]) -> dict[str, Any]:
    if not reports:
        return {}

    def med(vals: list[float]) -> float:
        return round(statistics.median(vals), 4) if vals else 0.0

    def med_or_none(vals: list[float]) -> float | None:
        return round(statistics.median(vals), 4) if vals else None

    def mean(vals: list[float]) -> float:
        return round(statistics.fmean(vals), 4) if vals else 0.0

    def extract(path: tuple[str, ...], subset: list[dict[str, Any]] | None = None) -> list[float]:
        src = reports if subset is None else subset
        out = []
        for r in src:
            cur: Any = r
            for k in path:
                cur = cur[k]
            out.append(float(cur))
        return out

    # P2-02: Exclude empty / unavailable distributions from aggregate medians while
    # preserving genuinely measured zeros (e.g. peaks_above_30_per_km2 == 0.0 on valid land).
    hl_reports = [
        r for r in reports
        if int(r["relief"]["height_land"].get("count", 1)) > 0
    ]
    lr_reports = [
        r for r in reports
        if r["relief"].get("local_relief_available", True)
        and int(r["relief"]["local_relief_amplitude"].get("count", 1)) > 0
    ]
    prom_reports = [
        r for r in reports
        if r["relief"].get("prominence_available", True)
    ]
    slope_reports = [
        r for r in reports
        if r["relief"].get("slope_available", True)
        and int(r["relief"]["slope_max_delta"].get("count", 1)) > 0
    ]
    chain_reports = [
        r for r in reports
        if int(r["hydrology"]["drainage_graph_exact"]["chain_length_blocks"].get("count", 1)) > 0
    ]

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
        "height_land_defined_windows": len(hl_reports),
        "height_land_p50_median": med_or_none(extract(("relief", "height_land", "p50"), hl_reports)),
        "height_land_p95_median": med_or_none(extract(("relief", "height_land", "p95"), hl_reports)),
        "height_land_p99_median": med_or_none(extract(("relief", "height_land", "p99"), hl_reports)),
        "height_land_max_median": med_or_none(extract(("relief", "height_land", "max"), hl_reports)),
        "land_above_160_pct_median": med_or_none(extract(("relief", "land_above_160_pct"), hl_reports)),
        "local_relief_defined_windows": len(lr_reports),
        "local_relief_p95_median": med_or_none(extract(("relief", "local_relief_amplitude", "p95"), lr_reports)),
        "prominence_defined_windows": len(prom_reports),
        "peaks_above_30_per_km2_median": med_or_none(extract(("relief", "peaks_above_30_per_km2"), prom_reports)),
        "slope_defined_windows": len(slope_reports),
        "slope_p95_median": med_or_none(extract(("relief", "slope_max_delta", "p95"), slope_reports)),
        "chain_length_defined_windows": len(chain_reports),
        "chain_len_p50_median": med_or_none(extract(("hydrology", "drainage_graph_exact", "chain_length_blocks", "p50"), chain_reports)),
        "chain_len_p90_median": med_or_none(extract(("hydrology", "drainage_graph_exact", "chain_length_blocks", "p90"), chain_reports)),
        "chain_len_max_median": med_or_none(extract(("hydrology", "drainage_graph_exact", "chain_length_blocks", "max"), chain_reports)),
        "chain_ocean_pct_median": med_or_none(extract(("hydrology", "drainage_graph_exact", "chain_reaching_ocean_pct"), chain_reports)),
        "chain_ocean_or_lake_pct_median": med_or_none(
            [
                value
                for value in (
                    r["hydrology"]["drainage_graph_exact"].get(
                        "chain_reaching_ocean_or_connected_lake_pct"
                    )
                    for r in chain_reports
                )
                # An unmeasured lake leaves the share undefined; keep it out of
                # the median instead of treating it as zero (or crashing).
                if isinstance(value, (int, float)) and not isinstance(value, bool)
            ]
        ),
        "inland_terminal_lakes_mean": mean(extract(("hydrology", "drainage_graph_exact", "inland_terminal_lakes"))),
        "confluences_mean": mean(extract(("hydrology", "drainage_graph_exact", "confluences"))),
    }

    interior_comp_vals = [
        float(r["fragmentation"]["terrestrial_interior_components_per_km2"])
        for r in reports
        if "terrestrial_interior_components_per_km2" in r.get("fragmentation", {})
    ]
    if len(interior_comp_vals) == len(reports):
        agg["terrestrial_interior_components_per_km2_median"] = med(interior_comp_vals)
    else:
        agg["terrestrial_interior_components_per_km2_median"] = None

    # P2-04: Active flow saturation computed strictly over active nodes.
    sat_vals = [
        float(r["hydrology"]["drainage_graph_exact"]["active_flow_saturation"]["saturation_pct"])
        for r in reports
        if r["hydrology"]["drainage_graph_exact"]["active_flow_saturation"].get("defined")
    ]
    agg["active_flow_saturation_defined_windows"] = len(sat_vals)
    caps = {r["hydrology"]["drainage_graph_exact"]["active_flow_saturation"].get("flow_cap_value")
            for r in reports}
    agg["active_flow_cap_saturation_pct_median"] = med(sat_vals) if sat_vals and len(caps) == 1 else None

    water = [water_metrics(r["hydrology"]["drainage_graph_exact"]) for r in reports]
    for key in sorted(set().union(*water)):
        values = [w[key] for w in water if key in w]
        agg["water_" + key] = med(values)
        agg["defined_water_" + key] = len(values)

    # P3-01: Aggregate rasterized link connectivity across all tested links in the group.
    tested = sum(int(r["hydrology"]["rasterized_water"]["raster_links_tested"]) for r in reports)
    connected = sum(int(r["hydrology"]["rasterized_water"]["raster_links_connected"]) for r in reports)
    agg["raster_links_tested_total"] = tested
    agg["raster_links_connected_total"] = connected
    agg["raster_link_connectivity_pct"] = round(100.0 * connected / tested, 3) if tested > 0 else None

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
                "--micro-chunks", str(args.perf_micro_chunks),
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

    aggregates: dict[str, Any] = {}
    for preset in sorted(VALID_PRESETS):
        for group in ("fixed", "held_out", "fixed_extra", "supplementary_hydrology", "held_out_hydrology"):
            subset = [
                r for r in windows_out.values()
                if r["window"]["preset"] == preset and r["protocol_group"] == group
            ]
            if subset:
                aggregates[f"{preset}_{group}"] = aggregate_group(subset)

    summary = {
        "schema_version": SUMMARY_SCHEMA_VERSION,
        "quantile_method": "nearest_rank",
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
# Strict A/B Comparator (P2-01 + P2-02 + P2-03 + P2-04 + P3-01 + P3-02)
# ---------------------------------------------------------------------------

VALID_PROTOCOL_GROUPS = {
    "fixed",
    "held_out",
    "fixed_extra",
    "supplementary_hydrology",
    "held_out_hydrology",
}
FIXED_PROTOCOL_GROUPS = {"fixed", "fixed_extra", "supplementary_hydrology"}
HELD_OUT_PROTOCOL_GROUPS = {"held_out", "held_out_hydrology"}
VALID_PRESETS = {"macro", "regional", "local", "custom"}
SUPPORTED_QUANTILE_METHODS = {"nearest_rank"}

MEMORY_METRIC_KINDS: dict[str, str] = {
    "biome_region_dense_scratch_cap": "theoretical_cap",
    "biome_region_tiled_scratch_cap": "theoretical_cap",
    "drainage_cache_per_worker": "retained_cap",
    "province_cache_per_worker": "retained_cap",
    "worldgen_cache_total_per_worker": "retained_cap",
    "chunk_target_buffers": "retained_cap",
    "process_peak_rss": "process_peak_rss",
}

REQUIRED_REGION_STATS_KEYS = (
    "dense_tiles_total",
    "fallback_pixels_total",
    "peak_scratch_bytes",
)

REQUIRED_MEMORY_KEYS = (
    "drainage_cache_per_worker",
    "biome_region_dense_scratch_cap",
    "biome_region_tiled_scratch_cap",
    "chunk_target_buffers",
    "process_peak_rss",
)

# Additional worker-cache memory metrics mandatory for generator v4+.
REQUIRED_MEMORY_KEYS_V4_EXTRA = (
    "province_cache_per_worker",
    "worldgen_cache_total_per_worker",
)

# Phase F (#344) introduced the geology stencil at generator 8, so every
# later report must account for it explicitly (Phase J / #348).
REQUIRED_MEMORY_KEYS_GEOLOGY_SINCE_VERSION = 8
REQUIRED_MEMORY_KEYS_GEOLOGY_EXTRA = ("geology_cache_per_worker",)

# Per-version worker-cache components whose sum must equal
# worldgen_cache_total_per_worker (extend when future phases add caches).
# Generator 4 (Phase B / #340) adds the province stencil; generator 8
# (Phase F / #344) adds the geology stencil. Later versions keep Phase F's
# composition, so the strict A/B check now covers the whole v4 ladder
# instead of silently skipping it from generator 5 on (Phase J / #348).
_GEO_CACHE_COMPONENTS = (
    "drainage_cache_per_worker",
    "province_cache_per_worker",
    "geology_cache_per_worker",
)
WORKER_CACHE_COMPONENTS_BY_VERSION: dict[int, tuple[str, ...]] = {
    4: ("drainage_cache_per_worker", "province_cache_per_worker"),
    5: ("drainage_cache_per_worker", "province_cache_per_worker"),
    6: ("drainage_cache_per_worker", "province_cache_per_worker"),
    7: ("drainage_cache_per_worker", "province_cache_per_worker"),
    **{v: _GEO_CACHE_COMPONENTS for v in range(8, 12)},
}
# Final World Generation v4 generator version (Phase I / #347).
FINAL_V4_GENERATOR_VERSION = 11

METRIC_DEFINED_COUNTER: dict[str, str] = {
    "height_land_p50_median": "height_land_defined_windows",
    "height_land_p95_median": "height_land_defined_windows",
    "height_land_p99_median": "height_land_defined_windows",
    "height_land_max_median": "height_land_defined_windows",
    "land_above_160_pct_median": "height_land_defined_windows",
    "local_relief_p95_median": "local_relief_defined_windows",
    "peaks_above_30_per_km2_median": "prominence_defined_windows",
    "slope_p95_median": "slope_defined_windows",
    "chain_len_p50_median": "chain_length_defined_windows",
    "chain_len_p90_median": "chain_length_defined_windows",
    "chain_len_max_median": "chain_length_defined_windows",
    "chain_ocean_pct_median": "chain_length_defined_windows",
    "active_flow_cap_saturation_pct_median": "active_flow_saturation_defined_windows",
}


def _is_int(v: Any) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def _short_repr(v: Any, limit: int = 40) -> str:
    """Bounded repr for diagnostics: a 400-digit integer must not flood the log."""
    text = repr(v)
    # ASCII marker: diagnostics land on stderr, whose console encoding is not ours.
    return text if len(text) <= limit else text[: limit - 3] + "..."


def _is_finite_num(v: Any) -> bool:
    if not isinstance(v, (int, float)) or isinstance(v, bool):
        return False
    try:
        return math.isfinite(float(v))
    except OverflowError:
        return False


def _get_path(obj: Any, path: tuple[str, ...]) -> tuple[bool, Any]:
    cur = obj
    for key in path:
        if not isinstance(cur, dict) or key not in cur:
            return False, None
        cur = cur[key]
    return True, cur


def _require_finite(obj: Any, path: tuple[str, ...], ctx: str, errs: list[str]) -> float | None:
    found, val = _get_path(obj, path)
    dotted = ".".join(path)
    if not found:
        errs.append(f"{ctx}: missing required field '{dotted}'")
        return None
    if not _is_finite_num(val):
        errs.append(f"{ctx}: field '{dotted}' must be a finite number (got {val!r})")
        return None
    return float(val)


def _require_int(
    obj: Any,
    path: tuple[str, ...],
    ctx: str,
    errs: list[str],
    min_val: int | None = None,
) -> int | None:
    found, val = _get_path(obj, path)
    dotted = ".".join(path)
    if not found:
        errs.append(f"{ctx}: missing required integer field '{dotted}'")
        return None
    if not _is_int(val):
        errs.append(f"{ctx}: field '{dotted}' must be an integer (got {val!r})")
        return None
    if min_val is not None and val < min_val:
        errs.append(f"{ctx}: field '{dotted}' must be >= {min_val} (got {val})")
        return None
    return int(val)


def _expected_perf_count(cname: str, category: str, cfg: dict[str, Any]) -> int | None:
    if category == "micro_cache":
        if cname.startswith("micro_chunk_"):
            return int(cfg["micro_chunk_samples"])
        if cname.startswith("micro_point_"):
            return int(cfg["point_samples"])
        return None
    if category == "streaming":
        grid = int(cfg["chunk_grid"])
        return grid * grid
    if category == "map_region":
        return int(cfg["map_iterations"])
    return None


def _validate_window(
    wid: str,
    w: Any,
    label: str,
    gen_v: int,
    qmethod: str,
    fixed_seeds: set[int],
    held_out_seeds: set[int],
    completeness_issues: list[str],
    biome_id_registry: dict[int, str],
) -> list[str]:
    errs: list[str] = []
    ctx = f"{label}: window '{wid}'"
    if not isinstance(w, dict):
        return [f"{ctx}: must be an object"]

    wsv = w.get("schema_version")
    if not _is_int(wsv) or wsv not in SUPPORTED_WINDOW_SCHEMAS:
        errs.append(f"{ctx}: unsupported schema_version={wsv!r}")

    wqm = w.get("quantile_method")
    if not isinstance(wqm, str) or wqm != qmethod:
        errs.append(f"{ctx}: quantile_method={wqm!r} differs from summary quantile_method={qmethod!r}")

    if not _is_int(w.get("generator_version")) or w.get("generator_version") != gen_v:
        errs.append(
            f"{ctx}: generator_version={w.get('generator_version')!r} "
            f"differs from summary generator_version={gen_v}"
        )

    pid = w.get("protocol_id")
    if pid != wid:
        errs.append(f"{ctx}: protocol_id={pid!r} does not match window key '{wid}'")

    pgroup = w.get("protocol_group")
    if not isinstance(pgroup, str) or pgroup not in VALID_PROTOCOL_GROUPS:
        errs.append(
            f"{ctx}: invalid or missing protocol_group={pgroup!r} "
            f"(expected one of {sorted(VALID_PROTOCOL_GROUPS)})"
        )

    win = w.get("window")
    expected_samples: int | None = None
    if not isinstance(win, dict):
        errs.append(f"{ctx}: missing or non-object 'window'")
    else:
        preset = win.get("preset")
        if not isinstance(preset, str) or preset not in VALID_PRESETS:
            errs.append(f"{ctx}: invalid or missing window.preset={preset!r}")
        seed = _require_int(w, ("window", "seed"), ctx, errs)
        _require_int(w, ("window", "center_x"), ctx, errs)
        _require_int(w, ("window", "center_z"), ctx, errs)
        win_w = _require_int(w, ("window", "width"), ctx, errs, min_val=1)
        win_h = _require_int(w, ("window", "height"), ctx, errs, min_val=1)
        if win_w is not None and win_h is not None:
            expected_samples = win_w * win_h
        _require_int(w, ("window", "step_blocks"), ctx, errs, min_val=1)
        _require_int(w, ("window", "world_min_x"), ctx, errs)
        _require_int(w, ("window", "world_max_x"), ctx, errs)
        _require_int(w, ("window", "world_min_z"), ctx, errs)
        _require_int(w, ("window", "world_max_z"), ctx, errs)

        if seed is not None and isinstance(pgroup, str):
            if pgroup in HELD_OUT_PROTOCOL_GROUPS:
                if seed in fixed_seeds:
                    errs.append(f"{ctx}: held-out group '{pgroup}' uses fixed seed {seed}")
                elif held_out_seeds and seed not in held_out_seeds:
                    errs.append(f"{ctx}: held-out group '{pgroup}' seed {seed} not in held_out_seeds")
            elif pgroup in FIXED_PROTOCOL_GROUPS:
                if seed in held_out_seeds:
                    errs.append(f"{ctx}: fixed group '{pgroup}' uses held-out seed {seed}")
                elif fixed_seeds and seed not in fixed_seeds:
                    errs.append(f"{ctx}: fixed group '{pgroup}' seed {seed} not in fixed_seeds")

    # Required geographic, relief, and hydrology metrics.
    for path in (
        ("fragmentation", "terrestrial_components_per_km2"),
        ("fragmentation", "terrestrial_interior_area_blocks2", "p50"),
        ("fragmentation", "terrestrial_interior_area_blocks2", "p90"),
        ("fragmentation", "terrestrial_single_sample_fraction"),
        ("fragmentation", "terrestrial_boundary_transition_rate"),
        ("fragmentation", "effective_biome_count"),
        ("relief", "height_land", "p50"),
        ("relief", "height_land", "p95"),
        ("relief", "height_land", "p99"),
        ("relief", "height_land", "max"),
        ("relief", "land_above_160_pct"),
        ("relief", "local_relief_amplitude", "p95"),
        ("relief", "peaks_above_30_per_km2"),
        ("relief", "slope_max_delta", "p95"),
        ("hydrology", "drainage_graph_exact", "chain_length_blocks", "p50"),
        ("hydrology", "drainage_graph_exact", "chain_length_blocks", "p90"),
        ("hydrology", "drainage_graph_exact", "chain_length_blocks", "max"),
        ("hydrology", "drainage_graph_exact", "chain_reaching_ocean_pct"),
        ("hydrology", "drainage_graph_exact", "inland_terminal_lakes"),
        ("hydrology", "drainage_graph_exact", "confluences"),
        ("hydrology", "rasterized_water", "land_pct"),
        ("hydrology", "rasterized_water", "ocean_pct"),
        ("hydrology", "rasterized_water", "river_pct"),
        ("hydrology", "rasterized_water", "elevated_water_pct"),
    ):
        _require_finite(w, path, ctx, errs)

    # Optional availability / count fields: if present, must be properly typed.
    for bpath in (
        ("relief", "local_relief_available"),
        ("relief", "prominence_available"),
        ("relief", "slope_available"),
    ):
        found_b, val_b = _get_path(w, bpath)
        if found_b and not isinstance(val_b, bool):
            errs.append(f"{ctx}: {'.'.join(bpath)} must be boolean (got {val_b!r})")

    for cpath in (
        ("relief", "height_land", "count"),
        ("relief", "local_relief_amplitude", "count"),
        ("relief", "slope_max_delta", "count"),
        ("hydrology", "drainage_graph_exact", "chain_length_blocks", "count"),
    ):
        found_c, val_c = _get_path(w, cpath)
        if found_c and (not _is_int(val_c) or val_c < 0):
            errs.append(f"{ctx}: {'.'.join(cpath)} must be a non-negative integer (got {val_c!r})")

    # Optional interior components density: if present, must be finite.
    found_ic, val_ic = _get_path(w, ("fragmentation", "terrestrial_interior_components_per_km2"))
    if found_ic and not _is_finite_num(val_ic):
        errs.append(f"{ctx}: fragmentation.terrestrial_interior_components_per_km2 must be finite (got {val_ic!r})")

    if wsv == 3:
        graph = w.get("hydrology")
        graph = graph.get("drainage_graph_exact") if isinstance(graph, dict) else None
        if not isinstance(graph, dict):
            return errs + [f"{ctx}: missing v3 drainage graph"]
        for key in ("active_links", "active_nodes", "active_chains", "open_tarns",
                    "chains_to_connected_lake_ge_2000", "inland_terminal_lakes"):
            if not _is_int(graph.get(key)) or graph[key] < 0:
                errs.append(f"{ctx}: invalid {key}")
        for key, size, population in (("links_by_order", 4, "active_links"),
                                      ("discharge_histogram", 25, "active_nodes"),
                                      ("flow_histogram_active", 25, "active_nodes")):
            bins = graph.get(key)
            if (not isinstance(bins, list) or len(bins) != size or
                    any(not _is_int(n) or n < 0 for n in bins) or sum(bins) != graph.get(population)):
                errs.append(f"{ctx}: invalid {key}")
        if (_is_int(graph.get("open_tarns")) and _is_int(graph.get("active_links"))
                and graph["open_tarns"] > graph["active_links"]):
            errs.append(f"{ctx}: open_tarns ({graph['open_tarns']}) exceeds active_links ({graph['active_links']})")
        if (_is_int(graph.get("headwaters")) and _is_int(graph.get("active_chains"))
                and graph["headwaters"] != graph["active_chains"]):
            errs.append(f"{ctx}: headwaters ({graph['headwaters']}) != active_chains ({graph['active_chains']})")
        if (_is_int(graph.get("ocean_outlets")) and _is_int(graph.get("active_links"))
                and graph["ocean_outlets"] > graph["active_links"]):
            errs.append(f"{ctx}: ocean_outlets ({graph['ocean_outlets']}) exceeds active_links ({graph['active_links']})")

        cap_info = graph.get("active_flow_saturation")
        if (graph.get("discharge_cap") != 24 or not isinstance(cap_info, dict)
                or cap_info.get("flow_cap_value") != 24):
            errs.append(f"{ctx}: invalid v3 saturation caps")

        nodes = graph.get("active_nodes")
        discharge = graph.get("discharge_histogram")
        pct = graph.get("discharge_saturation_pct")
        if "discharge_saturation_pct" not in graph or (nodes == 0 and pct is not None):
            errs.append(f"{ctx}: invalid discharge_saturation_pct")
        elif _is_int(nodes) and nodes > 0 and isinstance(discharge, list) and discharge and _is_int(discharge[-1]):
            if not _is_finite_num(pct) or abs(pct - 100 * discharge[-1] / nodes) > 0.000051:
                errs.append(f"{ctx}: discharge saturation disagrees with histogram")

        flow_hist = graph.get("flow_histogram_active")
        if isinstance(cap_info, dict) and _is_int(nodes) and nodes >= 0:
            cap_nodes = cap_info.get("active_nodes")
            cap_sat = cap_info.get("saturated_active_nodes")
            cap_def = cap_info.get("defined")
            cap_pct = cap_info.get("saturation_pct")
            if not _is_int(cap_nodes) or cap_nodes != nodes:
                errs.append(f"{ctx}: active_flow_saturation.active_nodes ({cap_nodes!r}) != active_nodes ({nodes})")
            if not _is_int(cap_sat) or cap_sat < 0 or cap_sat > nodes:
                errs.append(f"{ctx}: invalid active_flow_saturation.saturated_active_nodes ({cap_sat!r})")
            elif isinstance(flow_hist, list) and len(flow_hist) == 25 and _is_int(flow_hist[-1]):
                if cap_sat != flow_hist[-1]:
                    errs.append(
                        f"{ctx}: active_flow_saturation.saturated_active_nodes ({cap_sat}) "
                        f"!= flow_histogram_active[-1] ({flow_hist[-1]})"
                    )
            if not isinstance(cap_def, bool) or cap_def != (nodes > 0):
                errs.append(f"{ctx}: active_flow_saturation.defined ({cap_def!r}) inconsistent with active_nodes ({nodes})")
            elif not cap_def:
                if cap_pct is not None or ( _is_int(cap_sat) and cap_sat != 0):
                    errs.append(f"{ctx}: undefined active_flow_saturation must have saturation_pct=null and saturated_active_nodes=0")
            elif _is_int(cap_sat):
                if not _is_finite_num(cap_pct) or abs(cap_pct - 100.0 * cap_sat / nodes) > 0.000051:
                    errs.append(f"{ctx}: active_flow_saturation.saturation_pct ({cap_pct!r}) disagrees with active counts ({cap_sat}/{nodes})")

        for key in WATER_DISTRIBUTIONS:
            stats = graph.get(key)
            if not isinstance(stats, dict) or not _is_int(stats.get("count")) or stats["count"] < 0:
                errs.append(f"{ctx}: invalid {key} distribution")
                continue
            cnt = stats["count"]
            if cnt == 0:
                for zkey in ("min", "p05", "p25", "p50", "p75", "p90", "p95", "p99", "max", "mean", "stddev"):
                    if zkey in stats:
                        zv = stats[zkey]
                        if not _is_finite_num(zv) or float(zv) != 0.0:
                            errs.append(f"{ctx}: empty {key} distribution (count=0) must have {zkey}=0 (got {zv!r})")
                continue
            qorder = [k for k in ("min", "p05", "p25", "p50", "p75", "p90", "p95", "p99", "max") if k in stats]
            if any(k not in stats for k in ("p50", "p90", "p99", "max")):
                errs.append(f"{ctx}: {key} missing required quantiles")
                continue
            values = [stats[q] for q in qorder]
            if any(not _is_finite_num(v) or float(v) < 0 for v in values) or [float(v) for v in values] != sorted(float(v) for v in values):
                errs.append(f"{ctx}: invalid {key} quantiles")
            if "mean" in stats:
                mv = stats["mean"]
                if not _is_finite_num(mv):
                    errs.append(f"{ctx}: {key}.mean must be finite (got {mv!r})")
                elif "min" in stats and "max" in stats and _is_finite_num(stats["min"]) and _is_finite_num(stats["max"]):
                    if float(mv) < float(stats["min"]) - 0.06 or float(mv) > float(stats["max"]) + 0.06:
                        errs.append(f"{ctx}: {key}.mean ({mv}) outside [min, max] ([{stats['min']}, {stats['max']}])")
            if "stddev" in stats and (not _is_finite_num(stats["stddev"]) or float(stats["stddev"]) < 0):
                errs.append(f"{ctx}: {key}.stddev must be non-negative (got {stats['stddev']!r})")

        nom = graph.get("nominal_width_blocks")
        if isinstance(nom, dict) and _is_int(nom.get("count")) and _is_int(graph.get("active_links")):
            if nom["count"] != graph["active_links"]:
                errs.append(
                    f"{ctx}: nominal_width_blocks.count ({nom['count']}) != active_links ({graph['active_links']})"
                )

        la = graph.get("lake_area")
        ld = graph.get("lake_depth")
        if isinstance(la, dict) and isinstance(ld, dict) and _is_int(la.get("count")) and _is_int(ld.get("count")):
            if la["count"] != ld["count"]:
                errs.append(f"{ctx}: lake_area.count ({la['count']}) != lake_depth.count ({ld['count']})")

        lakes_total = graph.get("inland_terminal_lakes")
        lake_cnt = la.get("count") if isinstance(la, dict) else None
        has_lake_meta = any(
            k in graph for k in (
                "lake_measurements_succeeded",
                "lake_measurements_empty",
                "lake_measurements_failed",
                "lake_measurement_status",
                "chains_to_unmeasured_lake",
                "chain_reaching_ocean_or_connected_lake_pct",
            )
        )
        if has_lake_meta:
            lsuc = graph.get("lake_measurements_succeeded")
            lemp = graph.get("lake_measurements_empty")
            lfail = graph.get("lake_measurements_failed")
            lstat = graph.get("lake_measurement_status")
            cunm = graph.get("chains_to_unmeasured_lake")
            for mkey, mval in (
                ("lake_measurements_succeeded", lsuc),
                ("lake_measurements_empty", lemp),
                ("lake_measurements_failed", lfail),
                ("chains_to_unmeasured_lake", cunm),
            ):
                if not _is_int(mval) or mval < 0:
                    errs.append(f"{ctx}: invalid {mkey} ({mval!r})")
            if _is_int(lsuc) and _is_int(lake_cnt) and lsuc != lake_cnt:
                errs.append(f"{ctx}: lake_measurements_succeeded ({lsuc}) != lake_area.count ({lake_cnt})")
            if _is_int(lsuc) and _is_int(lemp) and lemp > lsuc:
                errs.append(f"{ctx}: lake_measurements_empty ({lemp}) > lake_measurements_succeeded ({lsuc})")
            if _is_int(lsuc) and _is_int(lfail) and _is_int(lakes_total) and lsuc + lfail != lakes_total:
                errs.append(
                    f"{ctx}: lake_measurements_succeeded + failed ({lsuc}+{lfail}) != inland_terminal_lakes ({lakes_total})"
                )
            if _is_int(lakes_total) and _is_int(lsuc) and _is_int(lfail) and _is_int(cunm):
                if lakes_total == 0 and cunm == 0:
                    expected_lstat = "none"
                elif lfail == 0 and cunm == 0:
                    expected_lstat = "complete"
                elif lsuc > 0:
                    expected_lstat = "partial"
                else:
                    expected_lstat = "unavailable"
                if lstat != expected_lstat:
                    errs.append(f"{ctx}: lake_measurement_status={lstat!r} inconsistent (expected {expected_lstat!r})")
            if _is_int(lfail) and lfail > 0:
                completeness_issues.append(f"{ctx}: {lfail} terminal lake measurement(s) failed/unavailable")
            if _is_int(cunm) and cunm > 0:
                completeness_issues.append(f"{ctx}: {cunm} inland chain(s) ended at an unmeasured lake")
            if "chain_reaching_ocean_or_connected_lake_pct" not in graph:
                errs.append(f"{ctx}: missing chain_reaching_ocean_or_connected_lake_pct")
            else:
                comb_pct = graph.get("chain_reaching_ocean_or_connected_lake_pct")
                ac = graph.get("active_chains")
                if _is_int(ac) and _is_int(cunm):
                    if ac == 0 or cunm > 0:
                        if comb_pct is not None:
                            errs.append(
                                f"{ctx}: chain_reaching_ocean_or_connected_lake_pct must be null when "
                                f"active_chains==0 or chains_to_unmeasured_lake>0 (got {comb_pct!r})"
                            )
                    elif _is_int(graph.get("chains_to_connected_lake_ge_2000")) and _is_finite_num(graph.get("chain_reaching_ocean_pct")):
                        exp_comb = float(graph["chain_reaching_ocean_pct"]) + 100.0 * graph["chains_to_connected_lake_ge_2000"] / ac
                        if not _is_finite_num(comb_pct) or abs(float(comb_pct) - exp_comb) > 0.0021:
                            errs.append(
                                f"{ctx}: chain_reaching_ocean_or_connected_lake_pct ({comb_pct!r}) "
                                f"inconsistent with ocean + connected_lake ({exp_comb:.3f})"
                            )
        elif _is_int(lake_cnt) and _is_int(lakes_total) and lake_cnt != lakes_total:
            errs.append(
                f"{ctx}: lake_area.count ({lake_cnt}) != inland_terminal_lakes ({lakes_total}) "
                "without unavailable measurement accounting"
            )

        ac = graph.get("active_chains")
        c_conn = graph.get("chains_to_connected_lake_ge_2000")
        c_unm = graph.get("chains_to_unmeasured_lake", 0)
        ocean_pct = graph.get("chain_reaching_ocean_pct")
        inland_pct = graph.get("chain_terminating_inland_pct")
        has_tc = "truncated_chains" in graph
        tc = graph.get("truncated_chains")
        if has_tc:
            if not _is_int(tc) or int(tc) < 0 or (_is_int(ac) and int(tc) > int(ac)):
                errs.append(f"{ctx}: invalid truncated_chains={tc!r} for active_chains={ac!r}")
        if _is_int(ac) and _is_int(c_conn) and _is_int(c_unm):
            if c_conn + c_unm > ac:
                errs.append(f"{ctx}: connected + unmeasured lake arrivals ({c_conn}+{c_unm}) exceed active_chains ({ac})")
            if ac == 0:
                if _is_finite_num(ocean_pct) and float(ocean_pct) != 0.0:
                    errs.append(f"{ctx}: active_chains=0 requires chain_reaching_ocean_pct=0 (got {ocean_pct!r})")
                if _is_finite_num(inland_pct) and float(inland_pct) != 0.0:
                    errs.append(f"{ctx}: active_chains=0 requires chain_terminating_inland_pct=0 (got {inland_pct!r})")
            elif _is_finite_num(ocean_pct) and _is_finite_num(inland_pct):
                op, ip = float(ocean_pct), float(inland_pct)
                if op < 0.0 or op > 100.0 or ip < 0.0 or ip > 100.0 or op + ip > 100.002:
                    errs.append(f"{ctx}: invalid chain arrival percentages ocean={op}, inland={ip}")
                lc = graph.get("longest_chain")
                if has_tc and _is_int(tc) and 0 <= int(tc) <= int(ac):
                    expected_non_trunc_pct = 100.0 * (int(ac) - int(tc)) / int(ac)
                    if abs((op + ip) - expected_non_trunc_pct) > 0.005:
                        errs.append(
                            f"{ctx}: inconsistent chain termination accounting ocean ({op}) + inland ({ip}) "
                            f"!= expected non-truncated ({expected_non_trunc_pct:.3f}%) for truncated_chains={tc}/{ac}"
                        )
                    if int(tc) == 0 and isinstance(lc, dict) and lc.get("present") is True and lc.get("truncated") is True:
                        errs.append(f"{ctx}: truncated_chains=0 conflicts with longest_chain.truncated=true")
                if 100.0 * (c_conn + c_unm) / ac > ip + 0.002:
                    errs.append(
                        f"{ctx}: inland lake arrivals ({c_conn}+{c_unm} of {ac}) exceed "
                        f"chain_terminating_inland_pct ({ip}%)"
                    )
        cl = graph.get("chain_length_blocks")
        if isinstance(cl, dict) and _is_int(cl.get("count")) and _is_int(ac) and cl["count"] != ac:
            errs.append(f"{ctx}: chain_length_blocks.count ({cl['count']}) != active_chains ({ac})")
        ch = graph.get("chain_hops")
        if isinstance(ch, dict) and _is_int(ch.get("count")) and _is_int(ac) and ch["count"] != ac:
            errs.append(f"{ctx}: chain_hops.count ({ch['count']}) != active_chains ({ac})")

    # Active flow saturation.
    found_sat, sat = _get_path(w, ("hydrology", "drainage_graph_exact", "active_flow_saturation"))
    if not found_sat or not isinstance(sat, dict):
        errs.append(f"{ctx}: missing required object 'hydrology.drainage_graph_exact.active_flow_saturation'")
    else:
        sat_def = sat.get("defined")
        if not isinstance(sat_def, bool):
            errs.append(f"{ctx}: active_flow_saturation.defined must be boolean (got {sat_def!r})")
        elif sat_def:
            _require_finite(sat, ("saturation_pct",), f"{ctx}.active_flow_saturation", errs)

    # Raster link connectivity.
    tested = _require_int(w, ("hydrology", "rasterized_water", "raster_links_tested"), ctx, errs, min_val=0)
    conn = _require_int(w, ("hydrology", "rasterized_water", "raster_links_connected"), ctx, errs, min_val=0)
    if tested is not None and conn is not None and conn > tested:
        errs.append(f"{ctx}: raster_links_connected ({conn}) > raster_links_tested ({tested})")
    found_st, st_val = _get_path(w, ("hydrology", "rasterized_water", "raster_link_connectivity_status"))
    if not found_st or not isinstance(st_val, str) or not st_val:
        errs.append(f"{ctx}: missing or invalid 'hydrology.rasterized_water.raster_link_connectivity_status'")

    # Voxel audit exact.
    va = w.get("voxel_audit_exact")
    if not isinstance(va, dict) or not isinstance(va.get("enabled"), bool):
        errs.append(f"{ctx}: missing or invalid 'voxel_audit_exact.enabled'")
    elif va["enabled"]:
        _require_int(va, ("chunk_grid",), f"{ctx}.voxel_audit_exact", errs, min_val=1)
        _require_int(va, ("chunk_stride",), f"{ctx}.voxel_audit_exact", errs, min_val=1)
        for vpath in (
            ("vegetation", "canopy_column_pct"),
            ("vegetation", "logs_per_chunk"),
            ("vegetation", "foliage_per_chunk"),
            ("vegetation", "small_veg_per_chunk"),
            ("underground", "cave_air_pct"),
            ("surface_vs_post_erosion_height_delta", "mean_abs"),
        ):
            _require_finite(va, vpath, f"{ctx}.voxel_audit_exact", errs)

    # Biomes distribution (P2-01: missing distribution fails strict / warns partial;
    # any present but incomplete/inconsistent distribution is an integrity error in both modes).
    if "biomes" not in w or w["biomes"] is None:
        completeness_issues.append(f"{ctx}: missing required 'biomes' distribution")
    else:
        biomes = w["biomes"]
        if not isinstance(biomes, dict):
            errs.append(f"{ctx}: 'biomes' must be an object (got {type(biomes).__name__})")
        elif not biomes:
            errs.append(f"{ctx}: empty 'biomes' distribution (expected {expected_samples} samples)")
        else:
            seen_ids: dict[int, str] = {}
            total_samples = 0
            total_cov = 0.0
            all_entries_valid = True
            for bname, binfo in biomes.items():
                if not isinstance(bname, str) or not bname:
                    errs.append(f"{ctx}: invalid biome name key {bname!r}")
                    all_entries_valid = False
                    continue
                if not isinstance(binfo, dict):
                    errs.append(f"{ctx}: biome '{bname}' must be an object")
                    all_entries_valid = False
                    continue
                bid = _require_int(binfo, ("id",), f"{ctx}.biomes[{bname}]", errs, min_val=0)
                samples = _require_int(binfo, ("samples",), f"{ctx}.biomes[{bname}]", errs, min_val=0)
                cov = _require_finite(binfo, ("coverage_pct",), f"{ctx}.biomes[{bname}]", errs)
                if cov is not None and (cov < 0.0 or cov > 100.0):
                    errs.append(
                        f"{ctx}.biomes[{bname}]: coverage_pct={cov} out of valid range [0, 100]"
                    )
                    all_entries_valid = False
                if samples is None or cov is None:
                    all_entries_valid = False
                else:
                    total_samples += samples
                    total_cov += cov
                    if expected_samples is not None:
                        if samples > expected_samples:
                            errs.append(
                                f"{ctx}.biomes[{bname}]: samples={samples} exceeds window samples ({expected_samples})"
                            )
                            all_entries_valid = False
                        else:
                            expected_cov = 100.0 * samples / expected_samples
                            if abs(cov - expected_cov) > 1e-4:
                                errs.append(
                                    f"{ctx}.biomes[{bname}]: coverage_pct={cov} inconsistent with "
                                    f"samples={samples}/{expected_samples} (expected {expected_cov:.4f}%)"
                                )
                if bid is not None:
                    if bid in seen_ids and seen_ids[bid] != bname:
                        errs.append(
                            f"{ctx}: duplicate biome id={bid} for '{seen_ids[bid]}' and '{bname}'"
                        )
                    else:
                        seen_ids[bid] = bname
                    if bid in biome_id_registry and biome_id_registry[bid] != bname:
                        errs.append(
                            f"{ctx}: inconsistent biome id={bid} mapped to '{bname}' "
                            f"(previously '{biome_id_registry[bid]}')"
                        )
                    else:
                        biome_id_registry[bid] = bname

            if all_entries_valid and expected_samples is not None:
                if total_samples != expected_samples:
                    errs.append(
                        f"{ctx}: biome samples sum ({total_samples}) != expected window samples ({expected_samples})"
                    )
                sum_tol = max(1e-4, len(biomes) * 1e-4)
                if abs(total_cov - 100.0) > sum_tol:
                    errs.append(
                        f"{ctx}: biome coverage_pct sum ({total_cov:.4f}%) != 100.0% (tol={sum_tol:.4f}%)"
                    )

    return errs


def _validate_perf_entry(
    seed_k: str,
    p: Any,
    label: str,
    gen_v: int,
    qmethod: str,
    completeness_issues: list[str],
) -> list[str]:
    errs: list[str] = []
    ctx = f"{label}: perf seed '{seed_k}'"
    if not isinstance(p, dict):
        return [f"{ctx}: must be an object"]

    psv = p.get("schema_version")
    if not _is_int(psv) or psv not in SUPPORTED_PERF_SCHEMAS:
        errs.append(f"{ctx}: unsupported schema_version={psv!r}")

    pqm = p.get("quantile_method")
    if not isinstance(pqm, str) or pqm != qmethod:
        errs.append(f"{ctx}: quantile_method={pqm!r} differs from summary quantile_method={qmethod!r}")

    if not _is_int(p.get("generator_version")) or p.get("generator_version") != gen_v:
        errs.append(
            f"{ctx}: generator_version={p.get('generator_version')!r} "
            f"differs from summary generator_version={gen_v}"
        )

    if p.get("ok") is not True:
        errs.append(f"{ctx}: benchmark reported ok={p.get('ok')!r} (failed benchmarks are never valid)")

    seed = _require_int(p, ("seed",), ctx, errs)
    if seed is not None and str(seed) != str(seed_k):
        errs.append(f"{ctx}: internal seed={seed} does not match perf key '{seed_k}'")

    cfg = p.get("config")
    cfg_valid = False
    if not isinstance(cfg, dict):
        errs.append(f"{ctx}: missing or non-object 'config'")
    else:
        cfg_before = len(errs)
        for field in (
            "chunk_grid",
            "dispersed_stride",
            "micro_chunk_samples",
            "point_samples",
            "map_iterations",
            "map_size",
        ):
            _require_int(p, ("config", field), ctx, errs, min_val=1)
        cfg_valid = len(errs) == cfg_before

    cases = p.get("cases")
    if not isinstance(cases, dict) or not cases:
        errs.append(f"{ctx}: missing or empty 'cases'")
    else:
        for cname, c in cases.items():
            cctx = f"{ctx} case '{cname}'"
            if not isinstance(c, dict):
                errs.append(f"{cctx}: must be an object")
                continue
            cat = c.get("category")
            unit = c.get("unit")
            if not isinstance(cat, str) or not cat:
                errs.append(f"{cctx}: missing or invalid 'category'")
            if not isinstance(unit, str) or not unit:
                errs.append(f"{cctx}: missing or invalid 'unit'")

            fc = _require_int(c, ("failed_calls",), cctx, errs, min_val=0)
            if fc is not None and fc > 0:
                errs.append(f"{cctx}: failed_calls={fc} > 0 (failed benchmarks are never valid)")

            stats = c.get("stats")
            if not isinstance(stats, dict):
                errs.append(f"{cctx}: missing or non-object 'stats'")
            else:
                cnt = _require_int(stats, ("count",), f"{cctx}.stats", errs, min_val=1)
                for skey in ("p50", "p95", "p99", "max"):
                    _require_finite(stats, (skey,), f"{cctx}.stats", errs)
                if cnt is not None and cfg_valid and isinstance(cat, str):
                    expected_cnt = _expected_perf_count(cname, cat, cfg)
                    if expected_cnt is not None and cnt != expected_cnt:
                        errs.append(
                            f"{cctx}: stats.count={cnt} does not match config-derived expected count {expected_cnt}"
                        )
                if cnt is not None:
                    p95r = c.get("p95_representative")
                    p99r = c.get("p99_representative")
                    if not isinstance(p95r, bool):
                        errs.append(f"{cctx}: p95_representative must be boolean (got {p95r!r})")
                    elif p95r != (cnt >= 20):
                        errs.append(
                            f"{cctx}: p95_representative={p95r} inconsistent with stats.count={cnt} (expected {cnt >= 20})"
                        )
                    if not isinstance(p99r, bool):
                        errs.append(f"{cctx}: p99_representative must be boolean (got {p99r!r})")
                    elif p99r != (cnt >= 100):
                        errs.append(
                            f"{cctx}: p99_representative={p99r} inconsistent with stats.count={cnt} (expected {cnt >= 100})"
                        )

            # P2-01 A: region_stats is mandatory for map_region cases in strict mode.
            if cat == "map_region":
                if "region_stats" not in c or c["region_stats"] is None:
                    completeness_issues.append(f"{cctx}: missing required 'region_stats'")
                else:
                    rs = c["region_stats"]
                    if not isinstance(rs, dict):
                        errs.append(f"{cctx}: 'region_stats' must be an object (got {type(rs).__name__})")
                    else:
                        for rkey in REQUIRED_REGION_STATS_KEYS:
                            if rkey not in rs or rs[rkey] is None:
                                completeness_issues.append(f"{cctx}: missing required 'region_stats.{rkey}'")
                            else:
                                _require_int(rs, (rkey,), f"{cctx}.region_stats", errs, min_val=0)
            elif "region_stats" in c and c["region_stats"] is not None:
                rs = c["region_stats"]
                if not isinstance(rs, dict):
                    errs.append(f"{cctx}: 'region_stats' must be an object (got {type(rs).__name__})")
                else:
                    for rkey in REQUIRED_REGION_STATS_KEYS:
                        if rkey in rs and rs[rkey] is not None:
                            _require_int(rs, (rkey,), f"{cctx}.region_stats", errs, min_val=0)

    # P2-01 A: Required memory_bytes metrics mandatory in strict mode.
    if "memory_bytes" not in p or p["memory_bytes"] is None:
        completeness_issues.append(f"{ctx}: missing required 'memory_bytes'")
    else:
        mem = p["memory_bytes"]
        if not isinstance(mem, dict):
            errs.append(f"{ctx}: 'memory_bytes' must be an object (got {type(mem).__name__})")
        else:
            req_mem_keys = REQUIRED_MEMORY_KEYS + (REQUIRED_MEMORY_KEYS_V4_EXTRA if gen_v >= 4 else ())
            if gen_v >= REQUIRED_MEMORY_KEYS_GEOLOGY_SINCE_VERSION:
                req_mem_keys = req_mem_keys + REQUIRED_MEMORY_KEYS_GEOLOGY_EXTRA
            for req_mk in req_mem_keys:
                if req_mk not in mem or mem[req_mk] is None:
                    completeness_issues.append(f"{ctx}: missing required memory_bytes['{req_mk}']")
            for mk, mv in mem.items():
                if mv is None:
                    continue
                if not _is_int(mv) or mv < 0:
                    errs.append(f"{ctx}: memory_bytes['{mk}'] must be a non-negative integer (got {mv!r})")
            components = WORKER_CACHE_COMPONENTS_BY_VERSION.get(gen_v)
            if (
                components
                and "worldgen_cache_total_per_worker" in mem
                and mem["worldgen_cache_total_per_worker"] is not None
            ):
                total = mem["worldgen_cache_total_per_worker"]
                comp_vals = [mem.get(ck) for ck in components]
                if _is_int(total) and total >= 0 and all(_is_int(v) and v >= 0 for v in comp_vals):
                    expected_total = sum(comp_vals)
                    if total != expected_total:
                        errs.append(
                            f"{ctx}: inconsistent memory_bytes['worldgen_cache_total_per_worker']={total} "
                            f"!= sum({', '.join(components)})={expected_total}"
                        )

    return errs


def _group_windows_by_bucket(windows: dict[str, dict[str, Any]]) -> dict[str, list[dict[str, Any]]]:
    buckets: dict[str, list[dict[str, Any]]] = {}
    for wid in sorted(windows.keys()):
        w = windows[wid]
        bname = f"{w['window']['preset']}_{w['protocol_group']}"
        buckets.setdefault(bname, []).append(w)
    return buckets


def _validate_aggregates_against_windows(
    doc: dict[str, Any],
    label: str,
) -> list[str]:
    errs: list[str] = []
    if "aggregates" not in doc:
        return errs
    aggs = doc["aggregates"]
    if not isinstance(aggs, dict):
        return [f"{label}: 'aggregates' must be an object (got {type(aggs).__name__})"]

    recomputed = {
        bname: aggregate_group(subset)
        for bname, subset in _group_windows_by_bucket(doc["windows"]).items()
    }
    for bname, stored in aggs.items():
        ctx = f"{label}: aggregate '{bname}'"
        if not isinstance(stored, dict):
            errs.append(f"{ctx}: must be an object (got {type(stored).__name__})")
            continue
        if bname not in recomputed:
            errs.append(f"{ctx}: no matching source windows for aggregate bucket")
            continue
        expected = recomputed[bname]
        for key, sval in stored.items():
            if key == "voxel_audit_exact":
                exp_v = expected.get("voxel_audit_exact")
                if sval is None and exp_v is None:
                    continue
                if not isinstance(sval, dict) or not isinstance(exp_v, dict):
                    errs.append(f"{ctx}: voxel_audit_exact mismatch against source windows")
                    continue
                for vkey, vval in sval.items():
                    if vkey not in exp_v:
                        continue
                    if not _is_finite_num(vval):
                        errs.append(f"{ctx}: voxel_audit_exact.{vkey} must be finite (got {vval!r})")
                    elif abs(float(vval) - float(exp_v[vkey])) > 1e-3:
                        errs.append(
                            f"{ctx}: voxel_audit_exact.{vkey}={vval} disagrees with source windows ({exp_v[vkey]})"
                        )
                continue
            if key not in expected:
                continue
            eval_v = expected[key]
            if sval is None or eval_v is None:
                if sval is not eval_v:
                    errs.append(f"{ctx}: metric '{key}'={sval!r} disagrees with source windows ({eval_v!r})")
            elif not _is_finite_num(sval):
                errs.append(f"{ctx}: metric '{key}' must be finite (got {sval!r})")
            elif abs(float(sval) - float(eval_v)) > 1e-3:
                errs.append(
                    f"{ctx}: metric '{key}'={sval} disagrees with source windows ({eval_v})"
                )
    return errs


def _validate_summary(doc: Any, label: str) -> tuple[list[str], list[str]]:
    errs: list[str] = []
    completeness_issues: list[str] = []
    if not isinstance(doc, dict):
        return [f"{label}: root JSON value must be an object (got {type(doc).__name__})"], completeness_issues

    sv = doc.get("schema_version")
    if not _is_int(sv) or sv not in SUPPORTED_SUMMARY_SCHEMAS:
        errs.append(
            f"{label}: unsupported summary schema_version={sv!r} "
            f"(supported: {sorted(SUPPORTED_SUMMARY_SCHEMAS)})"
        )
        return errs, completeness_issues

    qmethod = doc.get("quantile_method")
    if not isinstance(qmethod, str) or qmethod not in SUPPORTED_QUANTILE_METHODS:
        errs.append(
            f"{label}: unsupported or missing quantile_method={qmethod!r} "
            f"(supported: {sorted(SUPPORTED_QUANTILE_METHODS)})"
        )
        qmethod = "nearest_rank"

    gen_v = doc.get("generator_version")
    if not _is_int(gen_v) or gen_v < 1:
        errs.append(f"{label}: invalid top-level generator_version={gen_v!r}")
        gen_v = -1

    fixed_seeds: set[int] = set()
    held_out_seeds: set[int] = set()
    for field, target in (("fixed_seeds", fixed_seeds), ("held_out_seeds", held_out_seeds)):
        raw = doc.get(field, [])
        if not isinstance(raw, list) or not all(_is_int(s) for s in raw):
            errs.append(f"{label}: '{field}' must be a list of integers")
        else:
            target.update(int(s) for s in raw)
    overlap = sorted(fixed_seeds & held_out_seeds)
    if overlap:
        errs.append(f"{label}: fixed_seeds and held_out_seeds overlap on {overlap}")

    if "aggregates" in doc and not isinstance(doc["aggregates"], dict):
        errs.append(f"{label}: 'aggregates' must be an object (got {type(doc['aggregates']).__name__})")

    windows = doc.get("windows")
    windows_valid = False
    biome_id_registry: dict[int, str] = {}
    if not isinstance(windows, dict) or not windows:
        errs.append(f"{label}: missing or empty 'windows' map")
    else:
        win_errs_before = len(errs)
        for wid, w in windows.items():
            errs.extend(
                _validate_window(
                    wid,
                    w,
                    label,
                    gen_v,
                    qmethod,
                    fixed_seeds,
                    held_out_seeds,
                    completeness_issues,
                    biome_id_registry,
                )
            )
        windows_valid = len(errs) == win_errs_before

    if windows_valid and isinstance(doc.get("aggregates"), dict):
        errs.extend(_validate_aggregates_against_windows(doc, label))

    perf = doc.get("perf", {})
    if not isinstance(perf, dict):
        errs.append(f"{label}: 'perf' must be an object (got {type(perf).__name__})")
    else:
        for seed_k, p in perf.items():
            errs.extend(_validate_perf_entry(seed_k, p, label, gen_v, qmethod, completeness_issues))

    return errs, completeness_issues


def _check_window_compat(wid: str, bw: dict[str, Any], cw: dict[str, Any]) -> list[str]:
    errs: list[str] = []
    if bw.get("protocol_group") != cw.get("protocol_group"):
        errs.append(
            f"window '{wid}' protocol_group mismatch: "
            f"base={bw.get('protocol_group')!r} vs cand={cw.get('protocol_group')!r}"
        )
    bwin, cwin = bw["window"], cw["window"]
    for field in (
        "preset",
        "seed",
        "center_x",
        "center_z",
        "width",
        "height",
        "step_blocks",
        "world_min_x",
        "world_max_x",
        "world_min_z",
        "world_max_z",
    ):
        if bwin.get(field) != cwin.get(field):
            errs.append(f"window '{wid}' mismatch on {field}: base={bwin.get(field)!r} vs cand={cwin.get(field)!r}")
    bva, cva = bw["voxel_audit_exact"], cw["voxel_audit_exact"]
    if bva.get("enabled") != cva.get("enabled"):
        errs.append(f"window '{wid}' voxel_audit_exact.enabled mismatch: base={bva.get('enabled')} vs cand={cva.get('enabled')}")
    elif bva.get("enabled"):
        for field in ("chunk_grid", "chunk_stride"):
            if bva.get(field) != cva.get(field):
                errs.append(f"window '{wid}' voxel_audit_exact.{field} mismatch: base={bva.get(field)} vs cand={cva.get(field)}")
    return errs


def _check_perf_compat(seed_k: str, bp: dict[str, Any], cp: dict[str, Any]) -> list[str]:
    errs: list[str] = []
    if bp.get("quantile_method") != cp.get("quantile_method"):
        errs.append(
            f"perf '{seed_k}' quantile_method mismatch: "
            f"base={bp.get('quantile_method')!r} vs cand={cp.get('quantile_method')!r}"
        )
    if bp.get("seed") != cp.get("seed"):
        errs.append(f"perf '{seed_k}' seed mismatch: base={bp.get('seed')} vs cand={cp.get('seed')}")
    bcfg, ccfg = bp["config"], cp["config"]
    for field in (
        "chunk_grid",
        "dispersed_stride",
        "micro_chunk_samples",
        "point_samples",
        "map_iterations",
        "map_size",
    ):
        if bcfg.get(field) != ccfg.get(field):
            errs.append(f"perf '{seed_k}' config.{field} mismatch: base={bcfg.get(field)} vs cand={ccfg.get(field)}")
    return errs


def _format_height_pair(hl: dict[str, Any]) -> tuple[str, float | None, float | None]:
    if hl.get("count", 1) == 0:
        return "N/A", None, None
    p50 = float(hl["p50"])
    p95 = float(hl["p95"])
    return f"{p50:.0f} / {p95:.0f}", p50, p95


def _collect_biome_distribution(
    windows_base: list[dict[str, Any]],
    windows_cand: list[dict[str, Any]],
) -> tuple[list[tuple[int, str, float, float]], int]:
    if not windows_base or not windows_cand:
        return [], 0
    # P2-01 C: Compare biomes strictly on paired windows populated in BOTH reports.
    pairs = [
        (bw, cw)
        for bw, cw in zip(windows_base, windows_cand)
        if isinstance(bw.get("biomes"), dict) and bw["biomes"]
        and isinstance(cw.get("biomes"), dict) and cw["biomes"]
    ]
    if not pairs:
        return [], 0

    biome_ids: dict[str, int] = {}
    b_sums: dict[str, float] = {}
    c_sums: dict[str, float] = {}
    n = len(pairs)
    for bw, cw in pairs:
        for name, info in bw["biomes"].items():
            biome_ids.setdefault(name, int(info["id"]))
            b_sums[name] = b_sums.get(name, 0.0) + float(info["coverage_pct"])
        for name, info in cw["biomes"].items():
            biome_ids.setdefault(name, int(info["id"]))
            c_sums[name] = c_sums.get(name, 0.0) + float(info["coverage_pct"])

    rows: list[tuple[int, str, float, float]] = []
    for name in biome_ids:
        rows.append((biome_ids[name], name, b_sums.get(name, 0.0) / n, c_sums.get(name, 0.0) / n))
    rows.sort(key=lambda t: (t[0], t[1]))
    return rows, n


def compare_summaries(
    base: Any,
    cand: Any,
    allow_partial: bool = False,
) -> tuple[int, str, list[str]]:
    hard_errors: list[str] = []
    partial_warnings: list[str] = []

    b_errs, b_comp = _validate_summary(base, "baseline")
    c_errs, c_comp = _validate_summary(cand, "candidate")
    hard_errors.extend(b_errs)
    hard_errors.extend(c_errs)
    if allow_partial:
        partial_warnings.extend(b_comp)
        partial_warnings.extend(c_comp)
    else:
        hard_errors.extend(b_comp)
        hard_errors.extend(c_comp)
    if hard_errors:
        return 1, "", hard_errors

    if base.get("quantile_method") != cand.get("quantile_method"):
        hard_errors.append(
            f"quantile_method mismatch: base={base.get('quantile_method')!r} "
            f"vs cand={cand.get('quantile_method')!r}"
        )

    # Window set & per-window compatibility checks.
    b_wins = base["windows"]
    c_wins = cand["windows"]
    b_wids = set(b_wins.keys())
    c_wids = set(c_wins.keys())
    missing_wins = sorted(b_wids - c_wids)
    extra_wins = sorted(c_wids - b_wids)
    shared_wins = sorted(b_wids & c_wids)

    if missing_wins:
        msg = f"missing window(s) in candidate: {', '.join(missing_wins)}"
        (partial_warnings if allow_partial else hard_errors).append(msg)
    if extra_wins:
        msg = f"extra window(s) in candidate not in baseline: {', '.join(extra_wins)}"
        (partial_warnings if allow_partial else hard_errors).append(msg)
    if not shared_wins:
        hard_errors.append("no shared windows between baseline and candidate")

    for wid in shared_wins:
        hard_errors.extend(_check_window_compat(wid, b_wins[wid], c_wins[wid]))

    # Aggregate bucket & stored-key presence checks.
    b_aggs_stored = base.get("aggregates", {})
    c_aggs_stored = cand.get("aggregates", {})
    missing_aggs = sorted(set(b_aggs_stored.keys()) - set(c_aggs_stored.keys()))
    extra_aggs = sorted(set(c_aggs_stored.keys()) - set(b_aggs_stored.keys()))
    if missing_aggs:
        msg = f"missing aggregate bucket(s) in candidate: {', '.join(missing_aggs)}"
        (partial_warnings if allow_partial else hard_errors).append(msg)
    if extra_aggs:
        msg = f"extra aggregate bucket(s) in candidate: {', '.join(extra_aggs)}"
        (partial_warnings if allow_partial else hard_errors).append(msg)

    for bucket in sorted(set(b_aggs_stored.keys()) & set(c_aggs_stored.keys())):
        ba, ca = b_aggs_stored[bucket], c_aggs_stored[bucket]
        for k in sorted(set(ba.keys()) ^ set(ca.keys())):
            side = "candidate" if k in ba else "baseline"
            msg = f"aggregate '{bucket}' missing metric '{k}' in {side}"
            (partial_warnings if allow_partial else hard_errors).append(msg)

    # Perf seed & case checks.
    b_perf = base.get("perf", {})
    c_perf = cand.get("perf", {})
    missing_pseeds = sorted(set(b_perf.keys()) - set(c_perf.keys()))
    extra_pseeds = sorted(set(c_perf.keys()) - set(b_perf.keys()))
    shared_pseeds = sorted(set(b_perf.keys()) & set(c_perf.keys()))
    if missing_pseeds:
        msg = f"missing perf seed(s) in candidate: {', '.join(missing_pseeds)}"
        (partial_warnings if allow_partial else hard_errors).append(msg)
    if extra_pseeds:
        msg = f"extra perf seed(s) in candidate: {', '.join(extra_pseeds)}"
        (partial_warnings if allow_partial else hard_errors).append(msg)

    for sk in shared_pseeds:
        hard_errors.extend(_check_perf_compat(sk, b_perf[sk], c_perf[sk]))
        bcases = b_perf[sk]["cases"]
        ccases = c_perf[sk]["cases"]
        m_cases = sorted(set(bcases.keys()) - set(ccases.keys()))
        e_cases = sorted(set(ccases.keys()) - set(bcases.keys()))
        if m_cases:
            msg = f"perf seed '{sk}' missing case(s): {', '.join(m_cases)}"
            (partial_warnings if allow_partial else hard_errors).append(msg)
        if e_cases:
            msg = f"perf seed '{sk}' extra case(s): {', '.join(e_cases)}"
            (partial_warnings if allow_partial else hard_errors).append(msg)
        for cname in sorted(set(bcases.keys()) & set(ccases.keys())):
            if bcases[cname]["unit"] != ccases[cname]["unit"]:
                hard_errors.append(
                    f"perf seed '{sk}' case '{cname}' unit mismatch: "
                    f"base={bcases[cname]['unit']!r} vs cand={ccases[cname]['unit']!r}"
                )
            if bcases[cname]["category"] != ccases[cname]["category"]:
                hard_errors.append(
                    f"perf seed '{sk}' case '{cname}' category mismatch: "
                    f"base={bcases[cname]['category']!r} vs cand={ccases[cname]['category']!r}"
                )

    if hard_errors:
        return 1, "", hard_errors

    # Recompute aggregates strictly over the SHARED window population per bucket
    # so partial comparisons never compare medians across unequal populations (P2-01 C).
    shared_buckets_b: dict[str, list[dict[str, Any]]] = {}
    shared_buckets_c: dict[str, list[dict[str, Any]]] = {}
    for wid in shared_wins:
        bw, cw = b_wins[wid], c_wins[wid]
        bname = f"{bw['window']['preset']}_{bw['protocol_group']}"
        shared_buckets_b.setdefault(bname, []).append(bw)
        shared_buckets_c.setdefault(bname, []).append(cw)

    all_buckets_b = _group_windows_by_bucket(b_wins)
    all_buckets_c = _group_windows_by_bucket(c_wins)
    for bname in sorted(shared_buckets_b.keys()):
        n_shared = len(shared_buckets_b[bname])
        n_base = len(all_buckets_b.get(bname, []))
        n_cand = len(all_buckets_c.get(bname, []))
        if n_shared != n_base or n_shared != n_cand:
            partial_warnings.append(
                f"aggregate '{bname}' recomputed on shared subset ({n_shared} windows; "
                f"base had {n_base}, cand had {n_cand})"
            )

    # Build all Markdown body sections FIRST so every warning is collected before
    # rendering the PARTIAL COMPARISON header (P3-01).
    body_lines: list[str] = []

    # 1. Aggregate deltas (fixed, held_out, fixed_extra, supplementary hydrology).
    agg_rows: list[str] = []
    coverage_shifts: list[str] = []
    agg_keys = [
        "land_pct_median",
        "ocean_pct_median",
        "river_pct_median",
        "elevated_water_pct_median",
        "terrestrial_components_per_km2_median",
        "terrestrial_interior_components_per_km2_median",
        "terrestrial_interior_area_p50_median",
        "terrestrial_interior_area_p90_median",
        "single_sample_fraction_median",
        "terrestrial_edge_rate_median",
        "effective_biome_count_median",
        "height_land_p50_median",
        "height_land_p95_median",
        "height_land_p99_median",
        "height_land_max_median",
        "land_above_160_pct_median",
        "local_relief_p95_median",
        "peaks_above_30_per_km2_median",
        "slope_p95_median",
        "chain_len_p50_median",
        "chain_len_p90_median",
        "chain_len_max_median",
        "chain_ocean_pct_median",
        "inland_terminal_lakes_mean",
        "confluences_mean",
        "active_flow_cap_saturation_pct_median",
        "raster_links_tested_total",
        "raster_links_connected_total",
        "raster_link_connectivity_pct",
    ]
    for bucket in sorted(shared_buckets_b.keys()):
        b_agg = aggregate_group(shared_buckets_b[bucket])
        c_agg = aggregate_group(shared_buckets_c[bucket])
        n_win = b_agg["window_count"]
        seen_shift_counters: set[str] = set()
        water_keys = sorted(k for k in b_agg.keys() | c_agg.keys() if k.startswith("water_"))
        for k in agg_keys + water_keys:
            if k == "active_flow_cap_saturation_pct_median" and any("catchment_at_" in key for key in water_keys):
                continue
            bv, cv = b_agg.get(k), c_agg.get(k)
            cnt_key = METRIC_DEFINED_COUNTER.get(k)
            if k in water_keys:
                b_def = b_agg.get("defined_" + k, 0)
                c_def = c_agg.get("defined_" + k, 0)
                def_str = f"{b_def}/{c_def}"
            elif cnt_key is not None:
                b_def = int(b_agg.get(cnt_key, n_win))
                c_def = int(c_agg.get(cnt_key, n_win))
                def_str = f"{b_def}/{c_def}"
                if b_def != c_def and cnt_key not in seen_shift_counters:
                    seen_shift_counters.add(cnt_key)
                    coverage_shifts.append(
                        f"bucket `{bucket}` `{cnt_key}` changed: baseline={b_def}/{n_win} vs candidate={c_def}/{n_win}"
                    )
            else:
                def_str = f"{n_win}/{n_win}"
            if bv is None and cv is None:
                agg_rows.append(f"| `{bucket}` | {n_win} | {def_str} | `{k}` | N/A | N/A | N/A |")
            elif bv is None or cv is None:
                b_str = "N/A" if bv is None else f"{float(bv):.3f}"
                c_str = "N/A" if cv is None else f"{float(cv):.3f}"
                agg_rows.append(f"| `{bucket}` | {n_win} | {def_str} | `{k}` | {b_str} | {c_str} | N/A |")
            elif k in ("raster_links_tested_total", "raster_links_connected_total"):
                agg_rows.append(
                    f"| `{bucket}` | {n_win} | {def_str} | `{k}` | {int(bv)} | {int(cv)} | {int(cv) - int(bv):+d} |"
                )
            else:
                agg_rows.append(
                    f"| `{bucket}` | {n_win} | {def_str} | `{k}` | {float(bv):.3f} | {float(cv):.3f} | {float(cv) - float(bv):+.3f} |"
                )
        bva, cva = b_agg.get("voxel_audit_exact"), c_agg.get("voxel_audit_exact")
        if bva and cva:
            v_def = f"{int(bva['runs'])}/{int(cva['runs'])}"
            for vk in (
                "canopy_column_pct_median",
                "logs_per_chunk_median",
                "foliage_per_chunk_median",
                "small_veg_per_chunk_median",
                "cave_air_pct_median",
                "mean_abs_height_delta_median",
            ):
                bv, cv = float(bva[vk]), float(cva[vk])
                agg_rows.append(f"| `{bucket}` | {n_win} | {v_def} | `voxel.{vk}` | {bv:.3f} | {cv:.3f} | {cv - bv:+.3f} |")

    body_lines += [
        "## 1. Aggregate Geographic, Hydrology & Voxel Deltas",
        "",
    ]
    if coverage_shifts:
        body_lines.append("> **STATISTICAL COVERAGE SHIFT**: defined window populations differ between baseline and candidate:")
        for cs_msg in coverage_shifts:
            body_lines.append(f"> - {cs_msg}")
        body_lines.append("")
    body_lines += [
        "| Bucket | N | Defined (B/C) | Metric | Baseline | Candidate | Delta |",
        "|---|---:|---:|---|---:|---:|---:|",
    ]
    body_lines.extend(agg_rows)

    # 2. Individual per-window comparison (ALL shared windows, incl. fixed_extra & supplementary).
    body_lines += [
        "",
        f"## 2. Per-Window Detailed Comparison ({len(shared_wins)} windows)",
        "",
        "| Window | Group | Land % (Δ) | Comp/km² (Δ) | Edge % (Δ) | Base H p50/p95 | Cand H p50/p95 | Δp50/Δp95 | Chain p50/max | ActSat % (Δ) | RasterConn (Base -> Cand) | Voxel Canopy/Cave |",
        "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|",
    ]
    for wid in shared_wins:
        bw, cw = b_wins[wid], c_wins[wid]
        grp = bw["protocol_group"]
        bl = float(bw["hydrology"]["rasterized_water"]["land_pct"])
        cl = float(cw["hydrology"]["rasterized_water"]["land_pct"])
        bc = float(bw["fragmentation"]["terrestrial_components_per_km2"])
        cc = float(cw["fragmentation"]["terrestrial_components_per_km2"])
        be = float(bw["fragmentation"]["terrestrial_boundary_transition_rate"]) * 100.0
        ce = float(cw["fragmentation"]["terrestrial_boundary_transition_rate"]) * 100.0

        # P3-02: Extract all 4 height percentile values cleanly without mixing base & cand.
        bh_str, bhp50, bhp95 = _format_height_pair(bw["relief"]["height_land"])
        ch_str, chp50, chp95 = _format_height_pair(cw["relief"]["height_land"])
        if bhp50 is not None and chp50 is not None and bhp95 is not None and chp95 is not None:
            dh_str = f"{chp50 - bhp50:+.0f} / {chp95 - bhp95:+.0f}"
        else:
            dh_str = "N/A"

        ch_p50 = float(cw["hydrology"]["drainage_graph_exact"]["chain_length_blocks"]["p50"])
        ch_max = float(cw["hydrology"]["drainage_graph_exact"]["chain_length_blocks"]["max"])
        bsat = bw["hydrology"]["drainage_graph_exact"]["active_flow_saturation"]
        csat = cw["hydrology"]["drainage_graph_exact"]["active_flow_saturation"]
        if bsat.get("flow_cap_value") != csat.get("flow_cap_value"):
            sat_str = f"N/A (caps {bsat.get('flow_cap_value')} → {csat.get('flow_cap_value')})"
        elif bsat["defined"] and csat["defined"]:
            sat_str = f"{float(csat['saturation_pct']):.1f} ({float(csat['saturation_pct']) - float(bsat['saturation_pct']):+.1f})"
        else:
            sat_str = "N/A"

        brw = bw["hydrology"]["rasterized_water"]
        crw = cw["hydrology"]["rasterized_water"]
        bt, bc_l = int(brw["raster_links_tested"]), int(brw["raster_links_connected"])
        ct, cc_l = int(crw["raster_links_tested"]), int(crw["raster_links_connected"])
        if bt > 0 or ct > 0:
            conn_str = f"{bc_l}/{bt} -> {cc_l}/{ct} ({crw['raster_link_connectivity_status']})"
        else:
            conn_str = "n/a"

        cva = cw["voxel_audit_exact"]
        vox_str = (
            f"{float(cva['vegetation']['canopy_column_pct']):.1f}% / {float(cva['underground']['cave_air_pct']):.1f}%"
            if cva["enabled"]
            else "—"
        )
        body_lines.append(
            f"| `{wid}` | `{grp}` | {cl:.1f} ({cl - bl:+.1f}) | {cc:.1f} ({cc - bc:+.1f}) | "
            f"{ce:.1f} ({ce - be:+.1f}) | {bh_str} | {ch_str} | {dh_str} | "
            f"{ch_p50:.0f}/{ch_max:.0f} | {sat_str} | {conn_str} | {vox_str} |"
        )

    water_rows = []
    for wid in shared_wins:
        before, after = (water_metrics(wins[wid]["hydrology"]["drainage_graph_exact"])
                         for wins in (b_wins, c_wins))
        for metric in sorted(before.keys() | after.keys()):
            old = f"{before[metric]:.3f}" if metric in before else "N/A"
            new = f"{after[metric]:.3f}" if metric in after else "N/A"
            water_rows.append(f"| `{wid}` | `{metric}` | {old} | {new} |")
    if water_rows:
        body_lines += ["", "### Hydrology by window", "",
                       "| Window | Metric | Baseline | Candidate |", "|---|---|---:|---:|", *water_rows]

    # 3. Individual Per-Biome Coverage Distribution (Fixed vs Held-Out, P2-02 C).
    biome_sections: list[tuple[str, list[tuple[int, str, float, float]], int, int]] = []
    for label_g, preferred_bucket, fallback_group in (
        ("Fixed (macro_fixed)", "macro_fixed", "fixed"),
        ("Held-Out (macro_held_out)", "macro_held_out", "held_out"),
    ):
        if preferred_bucket in shared_buckets_b:
            bw_list = shared_buckets_b[preferred_bucket]
            cw_list = shared_buckets_c[preferred_bucket]
            sec_title = label_g
        else:
            bw_list = [b_wins[wid] for wid in shared_wins if b_wins[wid]["protocol_group"] == fallback_group]
            cw_list = [c_wins[wid] for wid in shared_wins if c_wins[wid]["protocol_group"] == fallback_group]
            sec_title = f"{fallback_group} (shared windows)"
        rows, n_paired = _collect_biome_distribution(bw_list, cw_list)
        if n_paired < len(bw_list):
            partial_warnings.append(
                f"biome distribution '{sec_title}' compared on {n_paired}/{len(bw_list)} paired windows with biomes"
            )
        if rows:
            biome_sections.append((sec_title, rows, n_paired, len(bw_list)))

    if biome_sections:
        body_lines += [
            "",
            "## 3. Individual Biome Coverage Distribution (Fixed vs Held-Out)",
        ]
        for sec_title, rows, n_paired, n_total in biome_sections:
            body_lines += [
                "",
                f"### {sec_title} ({n_paired}/{n_total} shared windows)",
                "",
                "| ID | Biome | Base % | Cand % | Δ (pp) | Notes |",
                "|---:|---|---:|---:|---:|---|",
            ]
            for bid, bname, bpct, cpct in rows:
                delta = cpct - bpct
                notes: list[str] = []
                if bpct > 0.0 and cpct == 0.0:
                    notes.append("DISAPPEARED")
                elif bpct == 0.0 and cpct > 0.0:
                    notes.append("NEW")
                elif 0.0 < bpct < 1.0 and abs(delta) >= 0.5 * bpct:
                    notes.append("RARE_SHIFT")
                note_str = ", ".join(notes) if notes else "—"
                body_lines.append(
                    f"| {bid} | `{bname}` | {bpct:.4f} | {cpct:.4f} | {delta:+.4f} | {note_str} |"
                )

    # 4. CPU Performance Deltas + Map/Region Stats + Memory Accounting.
    if shared_pseeds:
        body_lines += [
            "",
            "## 4. CPU Performance Deltas (nearest_rank: p50 / p95 / p99 / max)",
            "",
            "| Seed | Case | N | Base p50 | Cand p50 | Base p95 | Cand p95 | p95 Δ% | Base p99 | Cand p99 | Cand Max | Repr(p95/p99) |",
            "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|",
        ]
        for sk in shared_pseeds:
            bcases = b_perf[sk]["cases"]
            ccases = c_perf[sk]["cases"]
            for cname in sorted(set(bcases.keys()) & set(ccases.keys())):
                bs = bcases[cname]["stats"]
                cs = ccases[cname]["stats"]
                bp95, cp95 = float(bs["p95"]), float(cs["p95"])
                pct = ((cp95 - bp95) / bp95 * 100.0) if bp95 > 0 else 0.0
                repr_str = f"{'Y' if ccases[cname]['p95_representative'] else 'low'}/{'Y' if ccases[cname]['p99_representative'] else 'low'}"
                body_lines.append(
                    f"| `{sk}` | `{cname}` | {cs['count']} | {float(bs['p50']):.3f} | {float(cs['p50']):.3f} | "
                    f"{bp95:.3f} | {cp95:.3f} | {pct:+.1f}% | {float(bs['p99']):.3f} | {float(cs['p99']):.3f} | "
                    f"{float(cs['max']):.3f} | {repr_str} |"
                )

        # 5. Map / Region Generation Statistics (region_stats, P2-02 A).
        region_rows: list[str] = []
        fallback_alerts: list[str] = []
        observed_peak_scratch: dict[str, tuple[int | None, int | None]] = {}
        for sk in shared_pseeds:
            bcases = b_perf[sk]["cases"]
            ccases = c_perf[sk]["cases"]
            b_peak_max: int | None = None
            c_peak_max: int | None = None
            for cname in sorted(set(bcases.keys()) & set(ccases.keys())):
                bc = bcases[cname]
                cc = ccases[cname]
                if bc["category"] != "map_region" and "region_stats" not in bc and "region_stats" not in cc:
                    continue
                brs = bc.get("region_stats")
                crs = cc.get("region_stats")
                for metric in ("dense_tiles_total", "fallback_pixels_total", "peak_scratch_bytes"):
                    bv = brs.get(metric) if isinstance(brs, dict) else None
                    cv = crs.get(metric) if isinstance(crs, dict) else None
                    if bv is None and cv is None:
                        region_rows.append(f"| `{sk}` | `{cname}` | `{metric}` | missing | missing | N/A | — |")
                        continue
                    b_disp = "missing" if bv is None else str(int(bv))
                    c_disp = "missing" if cv is None else str(int(cv))
                    d_disp = "N/A" if (bv is None or cv is None) else f"{int(cv) - int(bv):+d}"
                    flag = "—"
                    if metric == "fallback_pixels_total":
                        if cv is not None and int(cv) > 0:
                            flag = "WARNING: non-zero fallback"
                            fallback_alerts.append(
                                f"seed '{sk}' case '{cname}': candidate fallback_pixels_total={int(cv)} > 0 "
                                "(potential performance contract violation)"
                            )
                        elif bv is not None and int(bv) > 0:
                            flag = "baseline non-zero fallback"
                    if metric == "peak_scratch_bytes":
                        if bv is not None:
                            b_peak_max = int(bv) if b_peak_max is None else max(b_peak_max, int(bv))
                        if cv is not None:
                            c_peak_max = int(cv) if c_peak_max is None else max(c_peak_max, int(cv))
                    region_rows.append(f"| `{sk}` | `{cname}` | `{metric}` | {b_disp} | {c_disp} | {d_disp} | {flag} |")
            observed_peak_scratch[sk] = (b_peak_max, c_peak_max)

        if region_rows:
            body_lines += [
                "",
                "## 5. Map / Region Generation Statistics (`region_stats`)",
                "",
            ]
            if fallback_alerts:
                body_lines.append("> **FALLBACK CONTRACT WARNING**: non-zero `fallback_pixels_total` detected:")
                for alert in fallback_alerts:
                    body_lines.append(f"> - {alert}")
                body_lines.append("")
            body_lines += [
                "| Seed | Case | Metric | Baseline | Candidate | Delta | Status |",
                "|---|---|---|---:|---:|---:|---|",
            ]
            body_lines.extend(region_rows)

        # 6. Memory accounting deltas (static caps vs observed peak scratch vs process RSS, P2-02 E).
        body_lines += [
            "",
            "## 6. Memory Accounting Deltas (bytes)",
            "",
            "| Seed | Metric | Kind | Baseline | Candidate | Delta |",
            "|---|---|---|---:|---:|---:|",
        ]
        for sk in shared_pseeds:
            bmem = b_perf[sk].get("memory_bytes") or {}
            cmem = c_perf[sk].get("memory_bytes") or {}
            mem_keys = sorted(set(bmem.keys()) | set(cmem.keys()) | set(REQUIRED_MEMORY_KEYS))
            for mk in mem_keys:
                kind = MEMORY_METRIC_KINDS.get(mk, "other")
                bv = bmem.get(mk)
                cv = cmem.get(mk)
                b_disp = "missing" if bv is None else str(int(bv))
                c_disp = "missing" if cv is None else str(int(cv))
                d_disp = "N/A" if (bv is None or cv is None) else f"{int(cv) - int(bv):+d}"
                body_lines.append(f"| `{sk}` | `{mk}` | `{kind}` | {b_disp} | {c_disp} | {d_disp} |")
            b_obs, c_obs = observed_peak_scratch.get(sk, (None, None))
            if b_obs is not None or c_obs is not None:
                b_disp = "missing" if b_obs is None else str(b_obs)
                c_disp = "missing" if c_obs is None else str(c_obs)
                d_disp = "N/A" if (b_obs is None or c_obs is None) else f"{c_obs - b_obs:+d}"
                body_lines.append(
                    f"| `{sk}` | `region_stats.peak_scratch_bytes (max)` | `observed_peak_scratch` | "
                    f"{b_disp} | {c_disp} | {d_disp} |"
                )

    # Assemble header AFTER all warnings have been collected (P3-01).
    header_lines = [
        f"# Worldgen A/B Comparison (v{base['generator_version']} -> v{cand['generator_version']}, schema v{SUMMARY_SCHEMA_VERSION})",
        "",
    ]
    if partial_warnings:
        header_lines.append("> **PARTIAL COMPARISON (`--allow-partial`)**: coverage is incomplete:")
        for wmsg in partial_warnings:
            header_lines.append(f"> - {wmsg}")
        header_lines.append("")

    return 0, "\n".join(header_lines + body_lines) + "\n", partial_warnings


# ---------------------------------------------------------------------------
# World Generation v4 target-range gate (Epic #338 Phase J, issue #348)
#
# `docs/worldgen-v4-baseline.md` §4 states the numeric agreement for v4 and §5.1
# the qualitative rubric. This module turns the numeric part into an executable
# gate and keeps three things apart that must never be conflated:
#
#   * the *original objective* of §4 (`original`, mandatory on a documented
#     change), so a bar relaxed at closure stays visible and an improvement back
#     to it is accepted instead of being rejected for leaving the band;
#   * the *value measured at closure* (`measured_at_closure`), frozen next to the
#     bar it was compared against;
#   * the *temporary non-regression band* (`min`/`max` of the entry itself).
#
# A value inside the original band passes as `PASS_ORIGINAL_TARGET`; outside it
# but inside the accepted band as `PASS_DOCUMENTED_DEVIATION` (or
# `PASS_NON_REGRESSION` when the metric's methodology cannot express the
# objective at all); outside both bands it fails. `contract_audit` traces every
# numeric requirement of §4 to a required target, a documented deviation, an
# external test, an unmeasured requirement, or a deviation awaiting the
# maintainer's approval — nothing may disappear from the report.
# ---------------------------------------------------------------------------

TARGETS_SCHEMA_VERSION = 2
SUPPORTED_TARGET_SCHEMAS = {2}  # Schema 1 predates `original`/`contract_audit`.
DEFAULT_TARGETS_FILE = Path(__file__).resolve().parent / "fixtures" / "worldgen-v4-targets.json"

VALID_TARGET_KINDS = {"aggregate", "biome_coverage", "window_median"}
# `target`: the band is compared against the original objective and can pass it.
# `regression_guard`: the original objective is kept for the record but the
# metric cannot express it (methodology limitation), so only the guard band is
# enforced and the entry can never claim the objective is met.
VALID_TARGET_ROLES = {"target", "regression_guard"}
VALID_CONTRACT_STATUSES = {
    "required",  # gated automatically against the original §4 bar
    "documented_change",  # metric/methodology redefinition, original bar kept
    "pending_approval",  # threshold relaxed at closure, awaiting the maintainer
    # The maintainer approved the relaxed threshold, with a date, a scope and a
    # reference. It is no longer outstanding, but it is still a deviation: the
    # original §4 bar stays in the table and the gate keeps enforcing the band.
    "approved_deviation",
    "external_validation",  # proven by another named test, not by this protocol
    "not_measured",  # no measurement exists yet; follow-up recorded
    "visual_rubric",  # qualitative, judged by the Phase A §5.1 rubric
    # A guard band is satisfied, but the metric cannot demonstrate the objective
    # (e.g. boundary-censored patch areas). The requirement stays open until the
    # metric is replaced; a passing guard is never proof of the objective.
    "methodology_unresolved",
}

VERDICT_ORIGINAL = "PASS_ORIGINAL_TARGET"
VERDICT_DEVIATION = "PASS_DOCUMENTED_DEVIATION"
VERDICT_NON_REGRESSION = "PASS_NON_REGRESSION"
VERDICT_BELOW = "BELOW"
VERDICT_ABOVE = "ABOVE"
VERDICT_MISSING = "NOT_MEASURED"
VERDICT_INVALID = "INVALID"
PASS_VERDICTS = {VERDICT_ORIGINAL, VERDICT_DEVIATION, VERDICT_NON_REGRESSION}


class TargetError(Exception):
    """Malformed target document or summary: the gate fails closed."""


# --- Bands and verdicts ----------------------------------------------------


def _finite_bound(obj: dict[str, Any], key: str, label: str) -> float | None:
    """Read one bound. `_is_finite_num` rejects bools and huge-int overflow."""
    raw = obj.get(key)
    if raw is None:
        return None
    if not _is_finite_num(raw):
        raise TargetError(f"{label}: '{key}' must be a finite number (got {_short_repr(raw)})")
    return float(raw)


def _read_band(obj: dict[str, Any], label: str) -> tuple[float | None, float | None]:
    lower = _finite_bound(obj, "min", label)
    upper = _finite_bound(obj, "max", label)
    if lower is not None and upper is not None and lower > upper:
        raise TargetError(f"{label}: 'min' {lower:g} exceeds 'max' {upper:g}")
    return lower, upper


def _target_bounds(entry: dict[str, Any], label: str) -> tuple[float | None, float | None]:
    lower, upper = _read_band(entry, label)
    if lower is None and upper is None:
        raise TargetError(f"{label}: needs at least one of 'min' or 'max'")
    return lower, upper


def _in_band(value: float, band: tuple[float | None, float | None]) -> bool:
    lower, upper = band
    return (lower is None or value >= lower) and (upper is None or value <= upper)


def _loosest_band(
    first: tuple[float | None, float | None], second: tuple[float | None, float | None]
) -> tuple[float | None, float | None]:
    """Union of two bands, used only to name the failed direction."""
    lower = None if first[0] is None or second[0] is None else min(first[0], second[0])
    upper = None if first[1] is None or second[1] is None else max(first[1], second[1])
    return lower, upper


def _bands_connect(
    first: tuple[float | None, float | None], second: tuple[float | None, float | None]
) -> bool:
    """True when two bands touch or overlap (so progress between them is continuous).

    A documented change whose accepted band is separated from the original
    objective by a gap would fail the values that improve towards the objective
    (an ocean share of 27 % between a 14-26 band and a 28-45 objective), which is
    exactly the pathology the two-band design exists to avoid.
    """
    first_lower = -math.inf if first[0] is None else first[0]
    first_upper = math.inf if first[1] is None else first[1]
    second_lower = -math.inf if second[0] is None else second[0]
    second_upper = math.inf if second[1] is None else second[1]
    return max(first_lower, second_lower) <= min(first_upper, second_upper)


def _target_verdict(
    value: float | None,
    band: tuple[float | None, float | None],
    original: tuple[float | None, float | None] | None = None,
    role: str = "target",
) -> str:
    """Classify one measurement. A non-finite value can never be a pass.

    `role: target` compares the value against the original objective and then
    against the accepted band, so an improvement back to the objective passes as
    `PASS_ORIGINAL_TARGET`. `role: regression_guard` never claims the objective:
    the metric cannot demonstrate it, so a satisfied guard is only ever
    `PASS_NON_REGRESSION` and the original bar stays documentary (the requirement
    remains `methodology_unresolved` until the metric is replaced).
    """
    if value is None:
        return VERDICT_MISSING
    if not _is_finite_num(value):
        return VERDICT_INVALID
    measured = float(value)
    if role == "regression_guard":
        if _in_band(measured, band):
            return VERDICT_NON_REGRESSION
    elif original is None:
        if _in_band(measured, band):
            return VERDICT_ORIGINAL
    else:
        if _in_band(measured, original):
            return VERDICT_ORIGINAL
        if _in_band(measured, band):
            return VERDICT_DEVIATION
    merged = band if original is None else _loosest_band(band, original)
    if merged[0] is not None and measured < merged[0]:
        return VERDICT_BELOW
    return VERDICT_ABOVE


def _format_target_range(lower: float | None, upper: float | None, unit: str) -> str:
    if lower is not None and upper is not None:
        text = f"{lower:g}–{upper:g}"
    elif lower is not None:
        text = f"≥ {lower:g}"
    elif upper is not None:
        text = f"≤ {upper:g}"
    else:
        text = "n/a"
    return f"{text} {unit}".strip()


# --- Metric readers -------------------------------------------------------


def _target_aggregate(summary: dict[str, Any], bucket: str, metric: str) -> float:
    aggregates = summary.get("aggregates")
    if not isinstance(aggregates, dict):
        raise TargetError("summary: missing 'aggregates' object")
    agg = aggregates.get(bucket)
    if not isinstance(agg, dict):
        raise TargetError(
            f"summary: aggregate bucket '{bucket}' is missing "
            f"(present: {', '.join(sorted(aggregates)) or 'none'})"
        )
    node: Any = agg
    for part in metric.split("."):
        if not isinstance(node, dict) or part not in node:
            raise TargetError(
                f"summary: aggregate '{bucket}.{metric}' is absent, so the target that "
                "needs it cannot be evaluated (an incomplete summary is not a pass)"
            )
        node = node[part]
    value = node
    if value is None:
        raise TargetError(f"summary: aggregate '{bucket}.{metric}' is null (not measured)")
    if not _is_finite_num(value):
        raise TargetError(
            f"summary: '{bucket}.{metric}' is not a finite number ({_short_repr(value)})"
        )
    return float(value)


def _target_biome_coverage(
    summary: dict[str, Any],
    bucket: str,
    biome: str,
    windows_by_bucket: dict[str, list[dict[str, Any]]],
) -> tuple[float, int, int]:
    """Median coverage of ``biome`` over *every* window of the bucket.

    A window whose (exhaustive) distribution does not contain the biome has
    ``0.0`` coverage and stays in the population, so a biome that disappears
    from part of the protocol moves the median instead of being skipped. Only a
    malformed entry is an error; ``_validate_summary`` has already proven that
    each distribution sums to the window's sample count.
    """
    bucket_windows = windows_by_bucket.get(bucket, [])
    if not bucket_windows:
        raise TargetError(f"summary: no windows belong to bucket '{bucket}'")
    values: list[float] = []
    present = 0
    for w in bucket_windows:
        wid = w.get("protocol_id", "?")
        biomes = w.get("biomes")
        if not isinstance(biomes, dict) or not biomes:
            raise TargetError(f"window '{wid}': missing or empty 'biomes' layer")
        info = biomes.get(biome)
        if info is None:
            values.append(0.0)
            continue
        if not isinstance(info, dict):
            raise TargetError(f"window '{wid}': biomes['{biome}'] must be an object")
        if "coverage_pct" not in info:
            raise TargetError(f"window '{wid}': biomes['{biome}'] has no 'coverage_pct'")
        cov = info["coverage_pct"]
        if not _is_finite_num(cov):
            raise TargetError(
                f"window '{wid}': biomes['{biome}'].coverage_pct must be a finite number "
                f"(got {_short_repr(cov)})"
            )
        if not 0.0 <= float(cov) <= 100.0:
            raise TargetError(
                f"window '{wid}': biomes['{biome}'].coverage_pct={cov} is outside [0, 100]"
            )
        samples = info.get("samples")
        if samples is not None:
            if not _is_int(samples) or samples < 0:
                raise TargetError(
                    f"window '{wid}': biomes['{biome}'].samples must be a non-negative integer "
                    f"(got {samples!r})"
                )
            win = w.get("window")
            total = win["width"] * win["height"] if isinstance(win, dict) else None
            if isinstance(total, int) and total > 0:
                if samples > total:
                    raise TargetError(
                        f"window '{wid}': biomes['{biome}'].samples={samples} exceeds the "
                        f"window's {total} samples"
                    )
                expected = 100.0 * samples / total
                if abs(float(cov) - expected) > 1e-4:
                    raise TargetError(
                        f"window '{wid}': biomes['{biome}'].coverage_pct={cov} is inconsistent "
                        f"with samples={samples}/{total} ({expected:.4f}%)"
                    )
        if float(cov) > 0.0:
            present += 1
        values.append(float(cov))
    return round(statistics.median(values), 4), len(values), present


def _target_path_value(obj: Any, path: str, ctx: str) -> float:
    cur = obj
    for part in path.split("."):
        if not isinstance(cur, dict) or part not in cur:
            raise TargetError(f"{ctx}: '{path}' is not present in the window report")
        cur = cur[part]
    if cur is None:
        raise TargetError(f"{ctx}: '{path}' is null (not measured for this window)")
    if not _is_finite_num(cur):
        raise TargetError(f"{ctx}: '{path}' is not a finite number ({_short_repr(cur)})")
    return float(cur)


def _target_window_median(
    entry: dict[str, Any],
    bucket: str,
    windows_by_bucket: dict[str, list[dict[str, Any]]],
) -> tuple[float, int, int]:
    """Median of a per-window statistic over the windows selected by ``where``.

    Land-form metrics (patch area, effective biome count, slope) are only
    meaningful where the window actually contains the landform. With v4's larger
    continents a fixed 2 km window can sit entirely inside an ocean basin, so the
    ``where`` predicate selects the windows whose regime the metric describes;
    its sample count is printed next to the value so a thin population is
    visible instead of implied.
    """
    metric = entry["metric"]
    where = entry.get("where")
    bucket_windows = windows_by_bucket.get(bucket, [])
    if not bucket_windows:
        raise TargetError(f"summary: no windows belong to bucket '{bucket}'")
    where_min = where_max = None
    if isinstance(where, dict):
        where_min = _finite_bound(where, "min", f"target '{entry['id']}' where")
        where_max = _finite_bound(where, "max", f"target '{entry['id']}' where")
    values: list[float] = []
    for w in bucket_windows:
        wid = w.get("protocol_id", "?")
        if isinstance(where, dict):
            gate = _target_path_value(w, where["metric"], f"window '{wid}'")
            if where_min is not None and gate < where_min:
                continue
            if where_max is not None and gate > where_max:
                continue
        values.append(_target_path_value(w, metric, f"window '{wid}'"))
    if not values:
        raise TargetError(
            f"target '{entry['id']}' on bucket '{bucket}': the 'where' filter selected no "
            "window, so the metric is not measured (this is never a pass)"
        )
    return round(statistics.median(values), 4), len(values), len(values)


# --- Document validation --------------------------------------------------


def _validate_where(entry: dict[str, Any], ctx: str, errs: list[str]) -> None:
    if "where" not in entry:
        return
    where = entry["where"]
    if where is None:
        # Explicitly documented as "no regime filter"; only `window_median`
        # reads it, so `null` and an absent key mean the same thing.
        return
    if entry.get("kind") != "window_median":
        errs.append(f"{ctx}: 'where' is only meaningful for kind 'window_median'")
        return
    if not isinstance(where, dict):
        errs.append(f"{ctx}: 'where' must be an object or null (got {type(where).__name__})")
        return
    unknown = sorted(set(where) - {"metric", "min", "max"})
    if unknown:
        errs.append(f"{ctx}: 'where' has unknown key(s) {unknown}")
        return
    metric = where.get("metric")
    if not isinstance(metric, str) or not metric.strip():
        errs.append(f"{ctx}: 'where.metric' must be a non-empty path")
    try:
        lower, upper = _read_band(where, f"{ctx}: 'where'")
    except TargetError as exc:
        errs.append(str(exc))
        return
    if lower is None and upper is None:
        errs.append(f"{ctx}: 'where' needs at least one of 'min' or 'max'")


def _validate_target_entry(
    entry: Any, ctx: str, documented: bool, errs: list[str]
) -> str | None:
    if not isinstance(entry, dict):
        errs.append(f"{ctx}: must be an object")
        return None
    tid = entry.get("id")
    if not isinstance(tid, str) or not tid.strip():
        errs.append(f"{ctx}: 'id' must be a non-empty string (got {tid!r})")
        return None
    ctx = f"target '{tid}'" if not documented else f"documented change '{tid}'"
    label = entry.get("label")
    if not isinstance(label, str) or not label.strip():
        errs.append(f"{ctx}: 'label' must be a non-empty string")
    kind = entry.get("kind", "aggregate")
    if not isinstance(kind, str) or kind not in VALID_TARGET_KINDS:
        errs.append(
            f"{ctx}: unknown kind {_short_repr(kind)} "
            f"(expected one of {sorted(VALID_TARGET_KINDS)})"
        )
    role = entry.get("role", "target")
    if not isinstance(role, str) or role not in VALID_TARGET_ROLES:
        errs.append(
            f"{ctx}: unknown role {_short_repr(role)} "
            f"(expected one of {sorted(VALID_TARGET_ROLES)})"
        )
    elif role == "regression_guard" and not documented:
        errs.append(
            f"{ctx}: 'role': 'regression_guard' is only valid in 'documented_changes'; a guard "
            "cannot demonstrate a Phase A §4 objective, so it must never be gated as a required "
            "target"
        )
    if not isinstance(entry.get("unit", ""), str):
        errs.append(f"{ctx}: 'unit' must be a string")
    if kind == "biome_coverage":
        biome = entry.get("biome")
        if not isinstance(biome, str) or not biome.strip():
            errs.append(f"{ctx}: 'biome' must be a non-empty biome name")
    else:
        metric = entry.get("metric")
        if not isinstance(metric, str) or not metric.strip():
            errs.append(f"{ctx}: 'metric' must be a non-empty path")
        elif any(not part.strip() for part in metric.split(".")):
            errs.append(f"{ctx}: 'metric' path {metric!r} has an empty segment")
    buckets = entry.get("buckets")
    if not isinstance(buckets, list) or not buckets or not all(
        isinstance(b, str) and b.strip() for b in buckets
    ):
        errs.append(f"{ctx}: 'buckets' must be a non-empty list of aggregate bucket names")
    elif len(set(buckets)) != len(buckets):
        errs.append(f"{ctx}: 'buckets' has duplicates ({buckets})")
    band: tuple[float | None, float | None] | None = None
    try:
        band = _target_bounds(entry, ctx)
    except TargetError as exc:
        errs.append(str(exc))
    _validate_where(entry, ctx, errs)

    if documented:
        original = entry.get("original")
        original_band: tuple[float | None, float | None] | None = None
        if not isinstance(original, dict):
            errs.append(f"{ctx}: 'original' must record the Phase A §4 objective")
        else:
            try:
                original_band = _target_bounds(original, f"{ctx}: 'original'")
            except TargetError as exc:
                errs.append(str(exc))
        # P2-03: the accepted band must touch the objective, otherwise a value
        # improving towards the objective would fall in the gap and fail. Real
        # degradations are still rejected by the outer bounds; `regression_guard`
        # is exempt because its band is a one-sided protection, not a target.
        if band is not None and original_band is not None and role == "target":
            if not _bands_connect(band, original_band):
                errs.append(
                    f"{ctx}: accepted band "
                    f"{_format_target_range(band[0], band[1], '')} does not touch the original "
                    f"objective {_format_target_range(original_band[0], original_band[1], '')}; "
                    "a measurement improving towards the objective would fail the gate"
                )
        reason = entry.get("reason")
        if not isinstance(reason, str) or not reason.strip():
            errs.append(f"{ctx}: 'reason' must explain why the bar moved")
        closure = entry.get("measured_at_closure")
        if not isinstance(closure, dict) or not closure:
            errs.append(
                f"{ctx}: 'measured_at_closure' must map each bucket to the value measured at "
                "closure"
            )
        else:
            if isinstance(buckets, list) and all(isinstance(b, str) for b in buckets):
                missing = [b for b in buckets if b not in closure]
                extra = [b for b in closure if b not in buckets]
                if missing:
                    errs.append(f"{ctx}: 'measured_at_closure' is missing bucket(s) {missing}")
                if extra:
                    errs.append(f"{ctx}: 'measured_at_closure' has unknown bucket(s) {extra}")
            for bkey, bval in closure.items():
                if not _is_finite_num(bval):
                    errs.append(
                        f"{ctx}: 'measured_at_closure.{bkey}' must be a finite number "
                        f"(got {_short_repr(bval)})"
                    )
        approval = entry.get("requires_approval")
        if not isinstance(approval, bool):
            errs.append(f"{ctx}: 'requires_approval' must be true or false")
        decision = entry.get("approval")
        if decision is not None:
            _validate_decision(decision, f"{ctx}: 'approval'", errs,
                               statuses={"approved"}, require_follow_up=False)
            if isinstance(decision, dict) and decision.get("status") == "approved" \
                    and approval is True:
                errs.append(f"{ctx}: records an approval but still sets "
                            "'requires_approval': true — pick one")
            if isinstance(decision, dict) and decision.get("status") == "approved" \
                    and not isinstance(reason, str):
                errs.append(f"{ctx}: an approved deviation keeps its 'reason'")
        elif approval is True:
            pass  # pending: the maintainer has not decided yet
    else:
        for key in ("original", "measured_at_closure", "requires_approval"):
            if key in entry:
                errs.append(
                    f"{ctx}: a required target must not carry '{key}'; record a relaxation in "
                    "'documented_changes' instead"
                )
    return tid


#: Statuses whose gap can be carried by a recorded disposition.
DISPOSITION_STATUSES = {"not_measured", "methodology_unresolved", "external_validation",
                        "visual_rubric"}
#: Fields an approved decision must carry: when, how far, and by which reference.
DECISION_FIELDS = ("decided_on", "scope", "reference")


def _iso_date(value: str) -> "datetime.date | None":
    try:
        return datetime.date.fromisoformat(value)
    except ValueError:
        return None


def _validate_decision(record: Any, ctx: str, errs: list[str], *,
                       statuses: set[str], require_follow_up: bool) -> None:
    """Validate one approval/disposition/deferral record in place."""
    if not isinstance(record, dict):
        errs.append(f"{ctx}: must be an object")
        return
    status = record.get("status")
    if not isinstance(status, str) or status not in statuses:
        errs.append(f"{ctx}: unknown status {_short_repr(status)} (expected one of "
                    f"{sorted(statuses)})")
        return
    if status == "approved":
        for key in DECISION_FIELDS:
            value = record.get(key)
            if not isinstance(value, str) or not value.strip():
                errs.append(f"{ctx}: an approved decision needs '{key}'")
        decided = record.get("decided_on")
        if isinstance(decided, str) and decided.strip() and _iso_date(decided) is None:
            errs.append(f"{ctx}: 'decided_on' must be an ISO date (YYYY-MM-DD), got {decided!r}")
    follow_up = record.get("follow_up")
    if require_follow_up or (follow_up is not None):
        if not isinstance(follow_up, (str, int)) or isinstance(follow_up, bool) \
                or not str(follow_up).strip():
            errs.append(f"{ctx}: needs a 'follow_up' naming the tracking issue")
    unexpected = sorted(set(record) - {"status", *DECISION_FIELDS, "follow_up"})
    if unexpected:
        errs.append(f"{ctx}: unknown field(s) {', '.join(unexpected)}")


def _validate_target_document(doc: Any) -> None:
    """Fail closed on any malformed target document (P3-01).

    Raises :class:`TargetError` with every problem it found, so an editor fixes
    the document in one pass instead of chasing one message per run.
    """
    if not isinstance(doc, dict):
        raise TargetError("targets: root JSON value must be an object")
    sv = doc.get("schema_version")
    if not _is_int(sv) or sv not in SUPPORTED_TARGET_SCHEMAS:
        raise TargetError(
            f"targets: unsupported schema_version={sv!r} (supported: "
            f"{sorted(SUPPORTED_TARGET_SCHEMAS)})"
        )
    min_gen = doc.get("min_generator_version")
    if min_gen is not None and (not _is_int(min_gen) or min_gen < 1):
        raise TargetError(
            f"targets: 'min_generator_version' must be a positive integer (got {min_gen!r})"
        )

    errs: list[str] = []
    source = doc.get("source")
    if not isinstance(source, str) or not source.strip():
        errs.append("targets: 'source' must name the document the ranges come from")
    targets = doc.get("targets")
    if not isinstance(targets, list) or not targets:
        errs.append("targets: 'targets' must be a non-empty list")
        targets = []
    documented = doc.get("documented_changes", [])
    if not isinstance(documented, list):
        errs.append("targets: 'documented_changes' must be a list")
        documented = []
    audit = doc.get("contract_audit")
    if not isinstance(audit, list) or not audit:
        errs.append(
            "targets: 'contract_audit' must be a non-empty list tracing every numeric "
            "requirement of docs/worldgen-v4-baseline.md §4"
        )
        audit = []

    owners: dict[str, bool] = {}
    entry_by_id: dict[str, dict[str, Any]] = {}
    for entries, is_change in ((targets, False), (documented, True)):
        for idx, entry in enumerate(entries):
            section = "documented change" if is_change else "target"
            tid = _validate_target_entry(entry, f"{section} #{idx}", is_change, errs)
            if tid is None:
                continue
            if tid in owners:
                errs.append(f"targets: duplicate id '{tid}' (used by both sections or twice)")
            else:
                owners[tid] = is_change
                if isinstance(entry, dict):
                    entry_by_id[tid] = entry

    audited: dict[str, str] = {}
    seen_audit_ids: set[str] = set()
    for idx, entry in enumerate(audit):
        ctx = f"contract_audit #{idx}"
        if not isinstance(entry, dict):
            errs.append(f"{ctx}: must be an object")
            continue
        aid = entry.get("id")
        if not isinstance(aid, str) or not aid.strip():
            errs.append(f"{ctx}: 'id' must be a non-empty string")
            aid = ctx
        else:
            if aid in seen_audit_ids:
                errs.append(f"{ctx}: duplicate 'id' '{aid}'")
            seen_audit_ids.add(aid)
        requirement = entry.get("requirement")
        if not isinstance(requirement, str) or not requirement.strip():
            errs.append(f"{ctx}: 'requirement' must quote the §4 requirement")
        status = entry.get("status")
        if not isinstance(status, str) or status not in VALID_CONTRACT_STATUSES:
            errs.append(
                f"{ctx}: unknown status {_short_repr(status)} (expected one of "
                f"{sorted(VALID_CONTRACT_STATUSES)})"
            )
            continue
        refs = entry.get("entries", [])
        if refs is None:
            refs = []
        if not isinstance(refs, list) or not all(isinstance(r, str) and r.strip() for r in refs):
            errs.append(f"{ctx}: 'entries' must be a list of target/document id strings")
            refs = []
        if status in {"required", "documented_change", "pending_approval",
                      "approved_deviation"} and not refs:
            errs.append(f"{ctx}: status '{status}' must reference at least one entry id")
        for ref in refs:
            if ref not in owners:
                errs.append(f"{ctx}: unknown entry id '{ref}'")
                continue
            if ref in audited:
                errs.append(f"{ctx}: entry '{ref}' is already audited by '{audited[ref]}'")
            else:
                audited[ref] = aid
            is_change = owners[ref]
            if status == "required" and is_change:
                errs.append(f"{ctx}: status 'required' cannot point at documented change '{ref}'")
            if status in {"documented_change", "pending_approval"} and not is_change:
                errs.append(f"{ctx}: status '{status}' cannot point at required target '{ref}'")
            if status == "pending_approval":
                change = next((e for e in documented if isinstance(e, dict) and e.get("id") == ref), None)
                if isinstance(change, dict) and change.get("requires_approval") is not True:
                    errs.append(
                        f"{ctx}: '{ref}' is audited as pending approval but does not set "
                        "'requires_approval': true"
                    )
        if status == "external_validation":
            test = entry.get("test")
            if not isinstance(test, str) or not test.strip():
                errs.append(f"{ctx}: 'external_validation' needs a 'test' naming the check")
        if status == "not_measured":
            for key in ("follow_up", "missing_measurement"):
                raw = entry.get(key)
                if not isinstance(raw, str) or not raw.strip():
                    errs.append(f"{ctx}: 'not_measured' needs '{key}'")
        if status == "methodology_unresolved":
            for key in ("follow_up", "missing_measurement"):
                raw = entry.get(key)
                if not isinstance(raw, str) or not raw.strip():
                    errs.append(f"{ctx}: 'methodology_unresolved' needs '{key}'")
            if not refs:
                errs.append(
                    f"{ctx}: 'methodology_unresolved' must reference the regression guard(s) "
                    "whose objective it cannot demonstrate"
                )
        if status == "visual_rubric":
            axis = entry.get("rubric_axis")
            if not _is_int(axis) or not 1 <= axis <= 6:
                errs.append(
                    f"{ctx}: 'visual_rubric' needs a 'rubric_axis' between 1 and 6 "
                    "(docs/worldgen-v4-baseline.md §5.1)"
                )
        for ref in refs:
            ref_entry = entry_by_id.get(ref)
            if not isinstance(ref_entry, dict):
                continue
            is_guard = ref_entry.get("role", "target") == "regression_guard"
            # P3-01: the mapping is bidirectional and section agnostic, so a guard
            # cannot be smuggled in under another audit status (required included).
            if is_guard and status != "methodology_unresolved":
                errs.append(
                    f"{ctx}: '{ref}' is a regression guard, so the requirement it serves "
                    f"must be audited as 'methodology_unresolved' (got '{status}')"
                )
            if status == "methodology_unresolved" and not is_guard:
                errs.append(
                    f"{ctx}: '{ref}' is audited as methodology_unresolved but its role is "
                    f"{_short_repr(ref_entry.get('role', 'target'))}, not 'regression_guard'"
                )
            if status == "documented_change" and ref_entry.get("requires_approval") is True:
                errs.append(
                    f"{ctx}: '{ref}' relaxes an agreed threshold, so it must be audited as "
                    "'pending_approval', not 'documented_change'"
                )
            if status == "approved_deviation":
                decision = ref_entry.get("approval")
                approved = isinstance(decision, dict) and decision.get("status") == "approved"
                if not approved:
                    errs.append(
                        f"{ctx}: '{ref}' is audited as an approved deviation but records no "
                        "'approval' with a status of 'approved'"
                    )
            if status not in {"approved_deviation", "pending_approval"}:
                decision = ref_entry.get("approval")
                if isinstance(decision, dict) and decision.get("status") == "approved":
                    errs.append(
                        f"{ctx}: '{ref}' is approved by the maintainer, so it must be audited "
                        f"as 'approved_deviation', not '{status}'"
                    )
        disposition = entry.get("disposition")
        if disposition is not None:
            if status not in DISPOSITION_STATUSES:
                errs.append(
                    f"{ctx}: a disposition is only possible on "
                    f"{sorted(DISPOSITION_STATUSES)} (got '{status}')"
                )
            _validate_decision(disposition, f"{ctx}: 'disposition'", errs,
                               statuses={"pending", "approved"},
                               require_follow_up=isinstance(disposition, dict)
                               and disposition.get("status") == "pending")
    for tid in owners:
        if tid not in audited:
            errs.append(f"targets: entry '{tid}' is not traced by any contract_audit requirement")
    conditions = doc.get("technical_conditions", [])
    if not isinstance(conditions, list):
        errs.append("targets: 'technical_conditions' must be a list")
        conditions = []
    seen_conditions: set[str] = set()
    for idx, record in enumerate(conditions):
        ctx = f"technical_conditions #{idx}"
        if not isinstance(record, dict):
            errs.append(f"{ctx}: must be an object")
            continue
        cid = record.get("id")
        if not isinstance(cid, str) or not cid.strip():
            errs.append(f"{ctx}: 'id' must be a non-empty string")
        elif cid in seen_conditions:
            errs.append(f"{ctx}: duplicate 'id' '{cid}'")
        else:
            seen_conditions.add(cid)
        requirement = record.get("requirement")
        if not isinstance(requirement, str) or not requirement.strip():
            errs.append(f"{ctx}: 'requirement' must name the condition")
        status = record.get("status")
        if status not in {"pending", "satisfied"}:
            errs.append(f"{ctx}: unknown status {_short_repr(status)} "
                        "(expected 'pending' or 'satisfied')")
            continue
        detail = record.get("detail")
        if not isinstance(detail, str) or not detail.strip():
            errs.append(f"{ctx}: 'detail' must say what the condition is")
        if status == "satisfied":
            for key in ("decided_on", "evidence"):
                value = record.get(key)
                if not isinstance(value, str) or not value.strip():
                    errs.append(f"{ctx}: a satisfied condition needs '{key}'")
            decided = record.get("decided_on")
            if isinstance(decided, str) and decided.strip() and _iso_date(decided) is None:
                errs.append(f"{ctx}: 'decided_on' must be an ISO date (YYYY-MM-DD)")
    deferrals = doc.get("deferrals", [])
    if not isinstance(deferrals, list):
        errs.append("targets: 'deferrals' must be a list")
        deferrals = []
    seen_deferrals: set[str] = set()
    for idx, record in enumerate(deferrals):
        ctx = f"deferrals #{idx}"
        if not isinstance(record, dict):
            errs.append(f"{ctx}: must be an object")
            continue
        did = record.get("id")
        if not isinstance(did, str) or not did.strip():
            errs.append(f"{ctx}: 'id' must be a non-empty string")
        elif did in seen_deferrals:
            errs.append(f"{ctx}: duplicate 'id' '{did}'")
        else:
            seen_deferrals.add(did)
        requirement = record.get("requirement")
        if not isinstance(requirement, str) or not requirement.strip():
            errs.append(f"{ctx}: 'requirement' must quote what is deferred")
        _validate_decision({k: v for k, v in record.items() if k not in {"id", "requirement"}},
                           ctx, errs, statuses={"pending", "approved"},
                           require_follow_up=record.get("status") == "pending")
        refs = record.get("audit")
        if refs is not None:
            if not isinstance(refs, list) or not all(isinstance(r, str) for r in refs):
                errs.append(f"{ctx}: 'audit' must be a list of contract_audit ids")
            else:
                for ref in refs:
                    if ref not in seen_audit_ids:
                        errs.append(f"{ctx}: unknown contract_audit id '{ref}'")
    if errs:
        shown = errs[:12]
        more = "" if len(errs) <= 12 else f" (+{len(errs) - 12} more)"
        raise TargetError("target document is invalid: " + "; ".join(shown) + more)


# --- Summary / protocol validation ---------------------------------------


def _reference_protocol_windows() -> dict[str, dict[str, Any]]:
    """Reference window records, in the shape `_check_window_compat` reads.

    Built from :data:`PROTOCOL_WINDOWS`, so the gate has one source of truth for
    window identity, geometry, group and chunk-audit configuration.
    """
    records: dict[str, dict[str, Any]] = {}
    for spec in PROTOCOL_WINDOWS:
        size = int(spec["size"])
        step = int(spec["step"])
        half = size // 2
        cx, cz = spec["center"]
        records[spec["id"]] = {
            "protocol_group": spec["group"],
            "window": {
                "preset": spec["preset"],
                "seed": spec["seed"],
                "center_x": cx,
                "center_z": cz,
                "width": size,
                "height": size,
                "step_blocks": step,
                "world_min_x": cx - half * step,
                "world_max_x": cx + (size - half - 1) * step,
                "world_min_z": cz - half * step,
                "world_max_z": cz + (size - half - 1) * step,
            },
            "voxel_audit_exact": {
                "enabled": int(spec["chunks"]) > 0,
                "chunk_grid": int(spec["chunks"]),
                "chunk_stride": int(spec["chunk_stride"]),
            },
        }
    return records


def _reference_summary_view(summary: dict[str, Any]) -> dict[str, Any]:
    """Derived summary holding only the frozen protocol windows.

    Protocol extensions are legitimate, but they must not move the numbers the
    historical verdict is based on: adding favourable windows to a bucket could
    otherwise hide a regression of the reference population (and an unfavourable
    extension could fail a healthy one). The aggregates are recomputed from the
    retained windows rather than copied, so the view is self-consistent, and the
    caller's document is never modified.
    """
    reference = _reference_protocol_windows()
    windows = {wid: window for wid, window in summary["windows"].items() if wid in reference}
    buckets = _group_windows_by_bucket(windows)
    return {
        "schema_version": summary.get("schema_version"),
        "quantile_method": summary.get("quantile_method"),
        "generator_version": summary.get("generator_version"),
        "fixed_seeds": list(summary.get("fixed_seeds") or []),
        "held_out_seeds": list(summary.get("held_out_seeds") or []),
        "windows": windows,
        "aggregates": {name: aggregate_group(subset) for name, subset in buckets.items()},
        "perf": {},
    }


def _validate_target_summary(summary: Any, min_generator_version: int | None) -> list[str]:
    """Reuse the strict summary validator and add protocol completeness (P2-01).

    Returns informational notes (extra windows/seeds beyond the reference
    protocol). Any structural problem, any completeness issue and any deviation
    from the frozen window/seed population raises :class:`TargetError`.
    """
    if not isinstance(summary, dict):
        raise TargetError("summary: root JSON value must be an object")
    errs, completeness = _validate_summary(summary, "summary")
    if errs:
        shown = errs[:8]
        more = "" if len(errs) <= 8 else f" (+{len(errs) - 8} more)"
        raise TargetError("summary is structurally invalid: " + "; ".join(shown) + more)
    if completeness:
        shown = completeness[:8]
        more = "" if len(completeness) <= 8 else f" (+{len(completeness) - 8} more)"
        raise TargetError("summary is incomplete: " + "; ".join(shown) + more)
    gen_v = summary.get("generator_version")
    if not _is_int(gen_v) or gen_v < 1:
        raise TargetError(f"summary: invalid generator_version={gen_v!r}")
    if min_generator_version is not None and gen_v < min_generator_version:
        raise TargetError(
            f"summary: generator_version={gen_v} predates the target document's "
            f"min_generator_version={min_generator_version}"
        )

    reference = _reference_protocol_windows()
    windows = summary["windows"]
    missing = [wid for wid in reference if wid not in windows]
    if missing:
        raise TargetError(
            f"summary: {len(missing)} protocol window(s) missing — "
            f"{', '.join(missing[:6])}{'' if len(missing) <= 6 else ' …'}"
        )
    mismatches: list[str] = []
    for wid, reference_record in reference.items():
        mismatches.extend(_check_window_compat(wid, reference_record, windows[wid]))
    if mismatches:
        shown = mismatches[:8]
        more = "" if len(mismatches) <= 8 else f" (+{len(mismatches) - 8} more)"
        raise TargetError("summary: incompatible protocol: " + "; ".join(shown) + more)

    notes: list[str] = []
    for field, expected in (("fixed_seeds", FIXED_SEEDS), ("held_out_seeds", HELD_OUT_SEEDS)):
        declared = summary.get(field) or []
        missing_seeds = [s for s in expected if s not in declared]
        if missing_seeds:
            raise TargetError(f"summary: '{field}' is missing required seed(s) {missing_seeds}")
        extra_seeds = [s for s in declared if s not in expected]
        if extra_seeds:
            notes.append(f"'{field}' extends the reference population with {extra_seeds}")
    extra_windows = [wid for wid in windows if wid not in reference]
    if extra_windows:
        notes.append(
            f"{len(extra_windows)} window(s) beyond the reference protocol: "
            f"{', '.join(extra_windows[:6])}{'' if len(extra_windows) <= 6 else ' …'} — "
            "structurally validated but excluded from the gate population"
        )
    return notes


# --- Evaluation and report ------------------------------------------------


def _evaluate_target_entries(
    summary: dict[str, Any],
    entries: list[dict[str, Any]],
    section: str,
) -> tuple[list[str], list[dict[str, Any]]]:
    windows_by_bucket = _group_windows_by_bucket(summary["windows"])
    documented = section == "documented change"
    failures: list[str] = []
    rows: list[dict[str, Any]] = []
    for entry in entries:
        tid = entry["id"]
        label = entry.get("label", tid)
        kind = entry.get("kind", "aggregate")
        role = entry.get("role", "target")
        unit = entry.get("unit", "")
        lower, upper = _target_bounds(entry, f"target '{tid}'")
        original_band = None
        if documented:
            original = entry["original"]
            original_band = _target_bounds(original, f"documented change '{tid}': 'original'")
        where_metric = ""
        if kind == "window_median" and isinstance(entry.get("where"), dict):
            where_metric = entry["where"].get("metric", "")
        for bucket in entry["buckets"]:
            if kind == "aggregate":
                value = _target_aggregate(summary, bucket, entry["metric"])
                samples = present = 1
            elif kind == "biome_coverage":
                value, samples, present = _target_biome_coverage(
                    summary, bucket, entry["biome"], windows_by_bucket
                )
            else:
                value, samples, present = _target_window_median(entry, bucket, windows_by_bucket)
            verdict = _target_verdict(value, (lower, upper), original_band, role)
            if verdict in (VERDICT_MISSING, VERDICT_INVALID):
                raise TargetError(
                    f"target '{tid}' on '{bucket}': measured value {value!r} is not usable "
                    f"({verdict}); an unmeasured metric is never a pass"
                )
            row = {
                "id": tid,
                "label": label,
                "bucket": bucket,
                "value": value,
                "samples": samples,
                "present": present,
                "band": _format_target_range(lower, upper, unit),
                "original": (
                    _format_target_range(original_band[0], original_band[1], unit)
                    if original_band is not None
                    else _format_target_range(lower, upper, unit)
                ),
                "verdict": verdict,
                "role": role,
                "phase": entry.get("phase", ""),
                "reason": entry.get("reason", ""),
                "approval": (
                    "pending" if documented and entry.get("requires_approval")
                    else (f"approved {decision['decided_on']}"
                          if isinstance((decision := entry.get("approval")), dict)
                          and decision.get("status") == "approved" else "n/a")
                ),
                "closure": (entry.get("measured_at_closure", {}) or {}).get(bucket),
                "where": where_metric,
                "section": section,
            }
            rows.append(row)
            if verdict not in PASS_VERDICTS:
                detail = f"measured {value:g} outside {row['band']}"
                if original_band is not None:
                    detail += f" and outside the original bar {row['original']}"
                failures.append(f"{section} '{tid}' ({label}) on {bucket}: {verdict} ({detail})")
    return failures, rows


def _missing_measurement_evidence(entry: dict[str, Any]) -> str:
    """Shared `what is missing (follow-up ID)` wording for the two unmeasured statuses."""
    return f"{entry.get('missing_measurement')} (follow-up {entry.get('follow_up')})"


def _audit_evidence(entry: dict[str, Any]) -> str:
    status = entry.get("status")
    if status == "external_validation":
        evidence = f"`{entry.get('test')}`"
    elif status == "not_measured":
        evidence = _missing_measurement_evidence(entry)
    elif status == "methodology_unresolved":
        # P3-02: name the guards that carry the requirement, then the gap itself,
        # so the row says what is missing instead of only which entries it covers.
        guards = ", ".join(f"`{r}`" for r in entry.get("entries") or [])
        evidence = _missing_measurement_evidence(entry)
        if guards:
            evidence = f"{guards} — {evidence}"
    elif status == "visual_rubric":
        evidence = f"§5.1 rubric axis {entry.get('rubric_axis')} (human review)"
    elif status == "approved_deviation":
        evidence = ", ".join(f"`{r}`" for r in entry.get("entries") or []) or "—"
    else:
        evidence = ", ".join(f"`{r}`" for r in entry.get("entries") or []) or "—"
    disposition = entry.get("disposition")
    if isinstance(disposition, dict) and disposition.get("status") == "approved":
        evidence = (f"{evidence} — deferral approved {disposition.get('decided_on')} "
                    f"({disposition.get('reference')})")
    elif isinstance(disposition, dict):
        evidence = f"{evidence} — deferral pending ({disposition.get('follow_up')})"
    note = entry.get("note")
    if isinstance(note, str) and note:
        evidence = f"{evidence} — {note}"
    return evidence


def evaluate_targets(summary: Any, targets_doc: Any) -> tuple[int, str, list[str]]:
    """Check a baseline summary against the agreed v4 numeric contract.

    Returns ``(exit_code, markdown_report, failures)``. Malformed input raises
    :class:`TargetError`; the CLI turns that into exit code 2 so a typo, a
    truncated summary or a missing protocol window can never be mistaken for a
    pass. Exit code 1 means the summary is complete but has drifted.
    """
    _validate_target_document(targets_doc)
    min_gen = targets_doc.get("min_generator_version")
    notes = _validate_target_summary(summary, min_gen)
    # P2-01: the verdict is computed on the frozen protocol population only, so a
    # protocol extension can neither mask a regression nor invent a failure.
    population = _reference_summary_view(summary)

    failures: list[str] = []
    req_fail, req_rows = _evaluate_target_entries(population, targets_doc["targets"], "target")
    doc_fail, doc_rows = _evaluate_target_entries(
        population, targets_doc.get("documented_changes", []), "documented change"
    )
    failures.extend(req_fail)
    failures.extend(doc_fail)

    gen_v = summary["generator_version"]
    audit = targets_doc["contract_audit"]
    lines = [
        f"# World Generation v4 target-range gate (generator {gen_v}, "
        f"schema v{summary.get('schema_version')})",
        "",
        f"Source of the ranges: `{targets_doc.get('source', 'docs/worldgen-v4-baseline.md')}`.",
        "",
        f"Protocol: {len(PROTOCOL_WINDOWS)} reference windows "
        f"({len(FIXED_SEEDS)} fixed + {len(HELD_OUT_SEEDS)} held-out seeds) verified for "
        f"identity, geometry, group and chunk-audit configuration; "
        f"{len(summary['windows'])} window(s) submitted, "
        f"{len(population['windows'])} in the gate population "
        f"({len(summary.get('perf') or {})} perf seed(s) present).",
    ]
    for note in notes:
        lines.append(f"Note: {note}.")
    lines.extend(
        [
            "",
            "## Required targets",
            "",
            "| Target | Bucket | Measured | Original bar | Verdict | Phase |",
            "| --- | --- | ---: | --- | --- | --- |",
        ]
    )
    if req_rows:
        for row in req_rows:
            measured = f"{row['value']:.4g}"
            if row["where"] and row["samples"] > 1:
                measured += f" ({row['samples']} win, `{row['where']}` filter)"
            elif row["where"]:
                measured += f" ({row['samples']} win)"
            lines.append(
                f"| {row['label']} | `{row['bucket']}` | {measured} | {row['original']} | "
                f"{row['verdict']} | {row['phase']} |"
            )
    else:
        lines.append("| _none_ | — | — | — | — | — |")
    lines.extend(
        [
            "",
            "## Documented deviations",
            "",
            "Each row keeps the Phase A §4 objective, the value measured at closure and the "
            "temporary non-regression band. An approval is recorded on the row (date, scope, "
            "reference) and never removes the original bar. A value that returns inside the bar "
            "passes as `PASS_ORIGINAL_TARGET`; `PASS_NON_REGRESSION` means the metric cannot "
            "express the objective at all and only the guard band is enforced.",
            "",
            "| Change | Bucket | Measured | At closure | Original bar | Accepted band | "
            "Verdict | Approval | Why |",
            "| --- | --- | ---: | ---: | --- | --- | --- | --- | --- |",
        ]
    )
    if doc_rows:
        for row in doc_rows:
            measured = f"{row['value']:.4g}"
            if row["where"]:
                measured += f" ({row['samples']} win)"
            closure = "—" if row["closure"] is None else f"{row['closure']:.4g}"
            approval = row["approval"]
            lines.append(
                f"| {row['label']} | `{row['bucket']}` | {measured} | {closure} | "
                f"{row['original']} | {row['band']} | {row['verdict']} | {approval} | "
                f"{row['reason']} |"
            )
    else:
        lines.append("| _none_ | — | — | — | — | — | — | — | — |")

    lines.extend(
        [
            "",
            "## Phase A §4 contract audit",
            "",
            "Every numeric requirement of the Phase A baseline is traced to exactly one of: "
            "an automatically gated target, a documented deviation, an external test, a "
            "measurement that does not exist yet, a requirement whose objective cannot be "
            "demonstrated by the metric that guards it (`methodology_unresolved`, with the "
            "missing measurement and its follow-up), a deviation awaiting the maintainer, or a "
        "deviation the maintainer approved on a recorded date with a scope and a reference.",
            "",
            "| §4 requirement | Status | Evidence |",
            "| --- | --- | --- |",
        ]
    )
    status_counts: dict[str, int] = {s: 0 for s in sorted(VALID_CONTRACT_STATUSES)}
    for entry in audit:
        status = entry["status"]
        status_counts[status] = status_counts.get(status, 0) + 1
        lines.append(
            f"| {entry.get('requirement', entry.get('id'))} | `{status}` | "
            f"{_audit_evidence(entry)} |"
        )

    req_original = sum(1 for r in req_rows if r["verdict"] == VERDICT_ORIGINAL)
    req_below = sum(1 for r in req_rows if r["verdict"] == VERDICT_BELOW)
    req_above = sum(1 for r in req_rows if r["verdict"] == VERDICT_ABOVE)
    doc_original = sum(1 for r in doc_rows if r["verdict"] == VERDICT_ORIGINAL)
    doc_deviation = sum(1 for r in doc_rows if r["verdict"] == VERDICT_DEVIATION)
    doc_guard = sum(1 for r in doc_rows if r["verdict"] == VERDICT_NON_REGRESSION)
    doc_failed = sum(1 for r in doc_rows if r["verdict"] not in PASS_VERDICTS)
    documented_entries = targets_doc.get("documented_changes", [])
    approved_ids = sorted(
        {
            e["id"]
            for e in documented_entries
            if isinstance(e.get("approval"), dict) and e["approval"].get("status") == "approved"
        }
    )
    approved_dates = sorted(
        {
            e["approval"]["decided_on"]
            for e in documented_entries
            if isinstance(e.get("approval"), dict) and e["approval"].get("status") == "approved"
        }
    )
    pending_ids = sorted(
        {
            e["id"]
            for e in documented_entries
            if e.get("requires_approval") and e["id"] not in approved_ids
        }
    )
    gate_ok = not failures
    unresolved_ids = sorted(
        entry["id"]
        for entry in audit
        if entry.get("status") == "methodology_unresolved"
    )

    def _approved_disposition(entry: dict[str, Any]) -> bool:
        disposition = entry.get("disposition")
        return isinstance(disposition, dict) and disposition.get("status") == "approved"

    gap_ids = sorted(
        entry["id"]
        for entry in audit
        if entry.get("status") in ("not_measured", "methodology_unresolved",
                                   "external_validation")
    )
    open_gap_ids = sorted(
        entry["id"]
        for entry in audit
        if entry.get("status") in ("not_measured", "methodology_unresolved",
                                   "external_validation")
        and not _approved_disposition(entry)
    )
    deferred_gap_ids = sorted(
        entry["id"]
        for entry in audit
        if entry.get("status") in ("not_measured", "methodology_unresolved",
                                   "external_validation")
        and isinstance(entry.get("disposition"), dict)
    )
    approved_gap_ids = sorted(set(deferred_gap_ids) - set(
        entry["id"]
        for entry in audit
        if entry.get("status") in ("not_measured", "methodology_unresolved",
                                   "external_validation")
        and not _approved_disposition(entry)
    ))
    visual_ids = sorted(
        entry["id"] for entry in audit if entry.get("status") == "visual_rubric"
    )
    open_visual_ids = sorted(
        entry["id"]
        for entry in audit
        if entry.get("status") == "visual_rubric" and not _approved_disposition(entry)
    )
    conditions = targets_doc.get("technical_conditions") or []
    open_condition_ids = sorted(
        str(c.get("id")) for c in conditions
        if isinstance(c, dict) and c.get("status") != "satisfied"
    )
    deferrals = targets_doc.get("deferrals") or []
    approved_deferrals = [d for d in deferrals if isinstance(d, dict)
                          and d.get("status") == "approved"]
    pending_deferrals = [d for d in deferrals if not (isinstance(d, dict)
                                                      and d.get("status") == "approved")]
    contract_complete = (
        gate_ok
        and not pending_ids
        and not open_gap_ids
        and not open_visual_ids
        and not pending_deferrals
        and not open_condition_ids
    )
    lines.extend(
        [
            "",
            f"**Numeric gate:** {'PASS' if gate_ok else 'FAIL'} — "
            f"{req_original}/{len(req_rows)} required bucket evaluations meet the §4 bar "
            f"({req_below} below, {req_above} above); "
            f"{doc_deviation + doc_guard + doc_original}/{len(doc_rows)} documented entries "
            f"are inside their accepted band "
            f"({doc_original} back on the original bar, {doc_deviation} documented "
            f"deviations, {doc_guard} non-regression guards, {doc_failed} failed).",
            "",
            f"**Closure contract:** {'satisfied' if contract_complete else 'NOT satisfied'} — "
            f"{len(approved_ids) + len(pending_ids)} relaxed threshold(s), "
            f"{len(approved_ids)} approved by the maintainer"
            + (f" on {', '.join(approved_dates)}" if approved_dates else "")
            + f", {len(pending_ids)} awaiting approval; "
            f"{len(unresolved_ids)} §4 requirement(s) cannot be demonstrated by the metric that "
            f"guards them (a passing guard is not a proof), "
            f"{status_counts['not_measured']} have no measurement in the current protocol and "
            f"{status_counts['external_validation']} rests on an external test — "
            f"{len(deferred_gap_ids)} of those carry a tracked deferral, "
            f"{len(approved_gap_ids)} approved; "
            f"{len(open_visual_ids)} of {len(visual_ids)} rest on the §5.1 visual rubric with no "
            f"human verdict recorded; deferrals outside the §4 audit: "
            f"{len(approved_deferrals)} approved, {len(pending_deferrals)} pending; "
            f"technical conditions: {len(conditions) - len(open_condition_ids)} satisfied, "
            f"{len(open_condition_ids)} pending. "
            "The numeric gate alone does not close Epic #338.",
            "",
        ]
    )
    if pending_ids:
        lines.append(f"Awaiting approval: {', '.join(f'`{i}`' for i in pending_ids)}.")
        lines.append("")
    if unresolved_ids:
        lines.append(
            "Methodology unresolved (objective documented, not demonstrable with the current "
            f"metric): {', '.join(f'`{i}`' for i in unresolved_ids)}."
        )
        lines.append("")
    if deferrals:
        approved_text = ", ".join(
            f"{d.get('id')} ({d.get('decided_on')}, {d.get('reference')})"
            for d in approved_deferrals
        ) or "none"
        pending_text = ", ".join(
            f"{d.get('id')} ({d.get('follow_up')})" for d in pending_deferrals
        ) or "none"
        lines.append(f"Approved deferrals outside the §4 audit: {approved_text}.")
        lines.append(f"Deferrals still pending approval: {pending_text}.")
        lines.append("")
    if conditions:
        for condition in conditions:
            if not isinstance(condition, dict):
                continue
            if condition.get("status") == "satisfied":
                lines.append(f"Technical condition met: {condition.get('id')} — "
                             f"{condition.get('evidence')}.")
            else:
                lines.append(f"**Technical condition still pending: {condition.get('id')}** — "
                             f"{condition.get('detail')}.")
        lines.append("")
    if failures:
        lines.append("Misread or drifted entries:")
        lines.append("")
        lines.extend(f"- {f}" for f in failures)
        lines.append("")
    return (1 if failures else 0), "\n".join(lines), failures


def targets_cli(args: argparse.Namespace) -> int:
    try:
        summary = json.loads(Path(args.summary).read_text(encoding="utf-8"))
        targets_path = Path(args.targets) if args.targets else DEFAULT_TARGETS_FILE
        targets_doc = json.loads(targets_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        print(f"ERROR: failed to read JSON input: {exc}", file=sys.stderr)
        return 2
    try:
        rc, report, failures = evaluate_targets(summary, targets_doc)
    except TargetError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2
    if args.out:
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(report, encoding="utf-8")
        print(f"Wrote {out_path}")
    else:
        print(report)
    if failures:
        for f in failures:
            print(f"ERROR: {f}", file=sys.stderr)
    return rc


def compare_baselines_cli(args: argparse.Namespace) -> int:
    try:
        base = json.loads(Path(args.baseline).read_text(encoding="utf-8"))
        cand = json.loads(Path(args.candidate).read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        print(f"ERROR: failed to read JSON input: {exc}", file=sys.stderr)
        return 1
    rc, report, messages = compare_summaries(base, cand, allow_partial=args.allow_partial)
    if rc != 0:
        for m in messages:
            print(f"ERROR: {m}", file=sys.stderr)
        return rc
    if messages:
        for m in messages:
            print(f"WARNING: {m}", file=sys.stderr)
    if args.out:
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(report, encoding="utf-8")
        print(f"Wrote {out_path}")
    else:
        print(report)
    return 0


def main() -> int:
    # Windows consoles default to a legacy code page, and the reports contain
    # non-ASCII range/unit glyphs. Force UTF-8 on the streams we print to so a
    # report never crashes on encode (Phase J / #348).
    for stream in (sys.stdout, sys.stderr):
        reconfigure = getattr(stream, "reconfigure", None)
        if reconfigure is not None:
            try:
                reconfigure(encoding="utf-8", errors="replace")
            except (ValueError, OSError):
                pass
    parser = argparse.ArgumentParser(description="ft_vox multi-scale Worldgen Analyzer CLI")
    sub = parser.add_subparsers(dest="cmd", required=True)

    from worldgen_patch_bounds import run as patch_bounds
    bounds = sub.add_parser("patch-bounds", help="WG-J4 supplemental regional halo estimator")
    bounds.add_argument("--halo-dir", required=True, help="Separate halo CSV root (not baseline windows)")
    bounds.add_argument("--exe", help="Capture fresh halo grids; omit to read existing CSVs")
    bounds.set_defaults(func=lambda args: patch_bounds(args, PROTOCOL_WINDOWS))

    p_base = sub.add_parser("baseline", help="Capture full multi-scale baseline + perf")
    p_base.add_argument("--exe", required=True, help="Path to test_terrain executable")
    p_base.add_argument("--out-dir", required=True, help="Output directory")
    p_base.add_argument("--no-maps", action="store_true", help="Skip PNG map export")
    p_base.add_argument("--csv", action="store_true", help="Also export per-sample CSVs")
    p_base.add_argument("--skip-chunks", action="store_true", help="Skip exact chunk voxel audits")
    p_base.add_argument("--skip-perf", action="store_true", help="Skip CPU perf benchmarks")
    p_base.add_argument("--perf-chunk-grid", type=int, default=16)
    p_base.add_argument("--perf-micro-chunks", type=int, default=100)
    p_base.add_argument("--perf-point-samples", type=int, default=500)
    p_base.add_argument("--perf-map-iters", type=int, default=20)
    p_base.set_defaults(func=run_baseline)

    p_cmp = sub.add_parser("compare", help="Strictly compare two baseline_summary.json files")
    p_cmp.add_argument("baseline", help="Reference baseline_summary.json")
    p_cmp.add_argument("candidate", help="Candidate baseline_summary.json")
    p_cmp.add_argument("--allow-partial", action="store_true",
                       help="Allow missing/extra windows or perf cases and mark output as PARTIAL")
    p_cmp.add_argument("--out", default="", help="Optional markdown output path")
    p_cmp.set_defaults(func=compare_baselines_cli)

    p_tgt = sub.add_parser(
        "targets",
        help="Check a baseline_summary.json against the agreed Epic #338 v4 target ranges",
    )
    p_tgt.add_argument("summary", help="baseline_summary.json to evaluate")
    p_tgt.add_argument(
        "--targets",
        default="",
        help=f"Target document (default: {DEFAULT_TARGETS_FILE.name} next to this script)",
    )
    p_tgt.add_argument("--out", default="", help="Optional markdown output path")
    p_tgt.set_defaults(func=targets_cli)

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
