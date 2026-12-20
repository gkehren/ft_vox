#!/usr/bin/env python3
"""Parse and audit the WG-J6 benchmark reports (issue #348, PR #373).

The twelve raw reports under `docs/benchmarks/worldgen-v4-wg-j6/` are the source of
truth for every performance number quoted in the generated tables of
`docs/worldgen-v4-final.md` §7, published in `docs/worldgen-v4-benchmarks.md`. This
tool reads them, classifies each pass against the Phase A budgets and prints Markdown
or JSON, so the report can be regenerated instead of transcribed.

Usage:
    python tests/worldgen_benchmark_summary.py            # Markdown, all tables
    python tests/worldgen_benchmark_summary.py --json      # machine-readable
    python tests/worldgen_benchmark_summary.py --check     # validate the registry
    python tests/worldgen_benchmark_summary.py --table lod

Design rules:
  * A metric that a report does not print is an error, never a silent zero.
  * Budget verdicts depend on the scenario: only the passes that follow the Phase A
    protocol (`--benchmark 15`, 2 s warmup) receive a contract verdict; the extended,
    initial-load and 1024 passes are compared to the reference thresholds but marked
    `NOT_APPLICABLE` for contract conformance.
  * Pass ids and file names come from the registry below; a missing or duplicated
    pass is an error.
"""

from __future__ import annotations

import argparse
import json
import math
import re
import statistics
import sys
from dataclasses import dataclass, field
from pathlib import Path

REPORTS_DIR = Path(__file__).resolve().parent.parent / "docs" / "benchmarks" / "worldgen-v4-wg-j6"

CONTRACT = "contract"
EXTENDED = "extended"
INITIAL_LOAD = "initial_load"
SWITCH_1024 = "switch_1024"

SCENARIO_LABEL = {
    CONTRACT: "contract (15 s, 2 s warmup)",
    EXTENDED: "settled (60 s, 30 s warmup)",
    INITIAL_LOAD: "initial load (15 s, 0 s warmup)",
    SWITCH_1024: "dynamic 1024 switch",
}

#: file stem -> (pass id, seed, measured seconds, warmup seconds, scenario)
REGISTRY: dict[str, tuple[int, int, int, int, str]] = {
    "pass1_seed42_first_process": (1, 42, 15, 2, CONTRACT),
    "pass2_seed42_warm": (2, 42, 15, 2, CONTRACT),
    "pass3_seed42_warm": (3, 42, 15, 2, CONTRACT),
    "pass4_seed42_view_switch_1024": (4, 42, 15, 2, SWITCH_1024),
    "pass5_seed1337_control": (5, 1337, 15, 2, CONTRACT),
    "pass6_seed863251_control": (6, 863251, 15, 2, CONTRACT),
    "pass7_seed42_settled_512": (7, 42, 60, 30, EXTENDED),
    "pass8_seed42_settled_512_repeat": (8, 42, 60, 30, EXTENDED),
    "pass9_seed42_initial_load_512": (9, 42, 15, 0, INITIAL_LOAD),
    "pass10_seed42_view_switch_1024_60s": (10, 42, 60, 2, SWITCH_1024),
    "pass11_seed1337_settled_512": (11, 1337, 60, 30, EXTENDED),
    "pass12_seed863251_settled_512": (12, 863251, 60, 30, EXTENDED),
}

#: Phase A budgets (docs/benchmarks/issue-339-worldgen-v3-baseline.md), soft / hard.
BUDGETS: dict[str, tuple[float | None, float | None]] = {
    "gpu_avg": (1.50, 1.85),
    "gpu_p95": (2.20, 2.75),
    "frame_p95": (7.50, 9.00),
    "frame_p99": (12.50, 15.00),
    "terrain_gen": (3.10, 3.75),
    "mesh_build": (5.50, 6.20),
    "arena_peak_mb": (300.0, 400.0),
    "frames_over_33": (None, 2),
    "staging_failures": (None, 0),
    "pool_rejected": (None, 0),
}

#: Settings the Phase A protocol fixes; a report that disagrees is not the same campaign.
CONTRACT_VIEWPORT = (1920, 1080)
CONTRACT_VIEW_DIST = 512
CONTRACT_FRONT_BIAS = 0.3
CONTRACT_VSYNC = "off"
CONTRACT_PRESENT_MODE = "IMMEDIATE"
VIEW_SWITCH_TARGET = 1024
VIEW_SWITCH_PERCENT = 25
#: `Measured:` may differ from `Duration:` by the frame that closes the window.
MEASURED_TOLERANCE_S = 0.5
#: The reports print the pre-squash SHA; both commits carry the same tree.
REPORT_REVISIONS = {"658f948f3b70", "a087248"}

PASS = "PASS"
SOFT = "SOFT_CAP_EXCEEDED"
HARD = "HARD_CAP_EXCEEDED"
NOT_APPLICABLE = "NOT_APPLICABLE"
NOT_MEASURED = "NOT_MEASURED"


class ReportError(RuntimeError):
    """A required metric is missing or malformed in a raw report."""


def derive_scenario(duration_s: int, warmup_s: int, switch_blocks: int | None) -> str:
    """Classify a pass from what the report says it did, not from its file name."""
    if switch_blocks is not None:
        return SWITCH_1024
    if warmup_s == 0:
        return INITIAL_LOAD
    if duration_s >= 60:
        return EXTENDED
    return CONTRACT


@dataclass
class PassReport:
    stem: str
    pass_id: int
    seed: int
    duration_s: int
    warmup_s: int
    scenario: str
    metrics: dict[str, float] = field(default_factory=dict)
    lod_jobs: int = 0
    lod_avg_ms: float = 0.0
    lod_total_ms: float = 0.0
    measured_s: float = 0.0
    view_switch_blocks: int | None = None
    revision: str = ""

    def __getitem__(self, key: str) -> float:
        if key not in self.metrics:
            raise ReportError(f"{self.stem}: metric '{key}' is missing")
        return self.metrics[key]


def _search(pattern: str, text: str, label: str, stem: str, flags: int = re.MULTILINE) -> str:
    match = re.search(pattern, text, flags)
    if match is None:
        raise ReportError(f"{stem}: cannot find '{label}' (pattern {pattern!r})")
    return match.group(1)


def _match(pattern: str, text: str, label: str, stem: str,
           flags: int = re.MULTILINE) -> re.Match[str]:
    match = re.search(pattern, text, flags)
    if match is None:
        raise ReportError(f"{stem}: cannot find '{label}' (pattern {pattern!r})")
    return match


def _float(pattern: str, text: str, label: str, stem: str) -> float:
    return float(_search(pattern, text, label, stem))


def _int(pattern: str, text: str, label: str, stem: str) -> int:
    return int(_search(pattern, text, label, stem))


def parse_report(path: Path) -> PassReport:
    """Parse one raw report. Missing metrics raise :class:`ReportError`."""
    stem = path.stem
    if stem not in REGISTRY:
        raise ReportError(f"{stem}: not registered in REGISTRY")
    pass_id, seed, duration, warmup, scenario = REGISTRY[stem]
    text = path.read_text(encoding="utf-8", errors="replace")

    report = PassReport(stem, pass_id, seed, duration, warmup, scenario)
    m = report.metrics

    # --- identity: what the report says it did must match the registry ---------
    head = _match(r"^Seed: (\d+)  Duration: (\d+)s  Warmup: (\d+)s  "
                  r"Measured: ([\d.]+)s?  Frames: (\d+)$",
                  text, "Seed/Duration/Warmup line", stem)
    report_seed, report_duration, report_warmup, measured, _frames = head.groups()
    report_seed, report_duration, report_warmup = (int(report_seed), int(report_duration),
                                                   int(report_warmup))
    report.measured_s = float(measured)
    if report.measured_s <= 0.0:
        raise ReportError(f"{stem}: measured duration is {report.measured_s}s")

    view = _match(r"^Viewport: (\d+)x(\d+)  ViewDist: (\d+)  FrontBias: ([\d.]+)  "
                  r"VSync: (\w+)  PresentMode: (\w+)$",
                  text, "Viewport line", stem)
    viewport_w, viewport_h, view_dist, front_bias, vsync, present = view.groups()

    switch = re.search(r"^  View switch -> (\d+) blocks at (\d+)% of measurement$",
                       text, re.MULTILINE)
    switch_blocks = int(switch.group(1)) if switch else None
    switch_percent = int(switch.group(2)) if switch else None
    report.view_switch_blocks = switch_blocks

    revision = _match(r"^Revision: ([0-9a-f]{7,40})$", text, "Revision line", stem).group(1)
    report.revision = revision

    if report_seed != seed:
        raise ReportError(f"{stem}: report says Seed {report_seed}, registry says {seed}")
    if report_duration != duration:
        raise ReportError(f"{stem}: report says Duration {report_duration}s, "
                          f"registry says {duration}s")
    if report_warmup != warmup:
        raise ReportError(f"{stem}: report says Warmup {report_warmup}s, "
                          f"registry says {warmup}s")
    derived = derive_scenario(report_duration, report_warmup, switch_blocks)
    if derived != scenario:
        raise ReportError(f"{stem}: content is a {derived} pass, registry says {scenario}")
    if abs(report.measured_s - duration) > MEASURED_TOLERANCE_S:
        raise ReportError(f"{stem}: measured {report.measured_s}s for a {duration}s request")
    if (int(viewport_w), int(viewport_h)) != CONTRACT_VIEWPORT:
        raise ReportError(f"{stem}: viewport {viewport_w}x{viewport_h}, "
                          f"expected {CONTRACT_VIEWPORT[0]}x{CONTRACT_VIEWPORT[1]}")
    if int(view_dist) != CONTRACT_VIEW_DIST:
        raise ReportError(f"{stem}: initial ViewDist {view_dist}, "
                          f"expected {CONTRACT_VIEW_DIST}")
    if abs(float(front_bias) - CONTRACT_FRONT_BIAS) > 1e-6:
        raise ReportError(f"{stem}: FrontBias {front_bias}, expected {CONTRACT_FRONT_BIAS}")
    if vsync != CONTRACT_VSYNC or present != CONTRACT_PRESENT_MODE:
        raise ReportError(f"{stem}: VSync {vsync} / {present}, "
                          f"expected {CONTRACT_VSYNC} / {CONTRACT_PRESENT_MODE}")
    if scenario == SWITCH_1024:
        if switch_blocks != VIEW_SWITCH_TARGET or switch_percent != VIEW_SWITCH_PERCENT:
            raise ReportError(f"{stem}: view switch {switch_blocks} at {switch_percent}%, "
                              f"expected {VIEW_SWITCH_TARGET} at {VIEW_SWITCH_PERCENT}%")
    elif switch is not None:
        raise ReportError(f"{stem}: contains a view switch but is registered as {scenario}")
    if revision not in REPORT_REVISIONS:
        raise ReportError(f"{stem}: revision {revision} is not the validated tree")


    m["frames"] = _int(r"Frames: (\d+)", text, "Frames", stem)
    if m["frames"] == 0:
        raise ReportError(f"{stem}: no frame was measured")
    m["frame_avg"] = _float(r"^  avg ([\d.]+)  min", text, "frame avg", stem)
    m["frame_max"] = _float(r"^  avg [\d.]+  min [\d.]+  max ([\d.]+)", text, "frame max", stem)
    m["frame_p50"] = _float(r"^  p50 ([\d.]+)  p95", text, "frame p50", stem)
    m["frame_p95"] = _float(r"^  p50 [\d.]+  p95 ([\d.]+)", text, "frame p95", stem)
    m["frame_p99"] = _float(r"^  p50 [\d.]+  p95 [\d.]+  p99 ([\d.]+)", text, "frame p99", stem)
    m["frames_over_33"] = _int(r">33\.3ms: (\d+)", text, "frames >33.3ms", stem)
    m["streaming_ms"] = _float(r"^  Streaming ([\d.]+)", text, "Streaming", stem)

    m["terrain_jobs"] = _int(r"TerrainGen  n=(\d+)", text, "TerrainGen jobs", stem)
    m["terrain_gen"] = _float(r"TerrainGen  n=\d+  avgMs=([\d.]+)", text, "TerrainGen", stem)
    m["mesh_jobs"] = _int(r"MeshBuild   n=(\d+)", text, "MeshBuild jobs", stem)
    m["mesh_build"] = _float(r"MeshBuild   n=\d+  avgMs=([\d.]+)", text, "MeshBuild", stem)
    if m["terrain_jobs"] == 0 or m["mesh_jobs"] == 0:
        raise ReportError(f"{stem}: TerrainGen/n={m['terrain_jobs']} "
                          f"MeshBuild/n={m['mesh_jobs']} — a mean without a population "
                          f"cannot support a budget verdict")
    report.lod_jobs = _int(r"MeshLOD     n=(\d+)", text, "MeshLOD jobs", stem)
    report.lod_avg_ms = _float(r"MeshLOD     n=\d+  avgMs=([\d.]+)", text, "MeshLOD avg", stem)
    report.lod_total_ms = _float(r"MeshLOD     n=\d+  avgMs=[\d.]+  totalMs=([\d.]+)", text, "MeshLOD total", stem)
    m["mesh_lod_stage_total_ms"] = _float(r"^  mesh\.LOD n=\d+ totalMs=([\d.]+)", text, "mesh.LOD stage", stem)

    m["gpu_samples"] = _int(r"  samples=(\d+) avgMs=", text, "GPU samples", stem)
    if m["gpu_samples"] == 0:
        raise ReportError(f"{stem}: GPU samples=0 — a mean without a population "
                          f"cannot support a budget verdict")
    m["gpu_avg"] = _float(r"  samples=\d+ avgMs=([\d.]+)", text, "GPU avg", stem)
    m["gpu_p95"] = _float(r"  p95Ms=([\d.]+) p99Ms", text, "GPU p95", stem)
    m["gpu_p99"] = _float(r"  p95Ms=[\d.]+ p99Ms=([\d.]+)", text, "GPU p99", stem)

    peaks = _search(
        r"^Peaks: chunks=(\d+) draw=\d+ indirect\.commands\.peak=\d+ "
        r"qLoad/Gen/Mesh/Light=(\d+)/(\d+)/(\d+)/(\d+)",
        text,
        "Peaks line",
        stem,
    )
    m["chunks_peak"] = int(peaks) if isinstance(peaks, str) else 0
    # re-read the whole line for the remaining counters
    line = re.search(r"^Peaks: .*$", text, re.MULTILINE).group(0)
    m["chunks_peak"] = int(re.search(r"chunks=(\d+)", line).group(1))
    m["draw_peak"] = int(re.search(r"draw=(\d+)", line).group(1))
    m["indirect_peak"] = int(re.search(r"indirect\.commands\.peak=(\d+)", line).group(1))
    q = re.search(r"qLoad/Gen/Mesh/Light=(\d+)/(\d+)/(\d+)/(\d+)", line)
    if q is None:
        raise ReportError(f"{stem}: cannot find the queue counters in the Peaks line")
    m["q_load_peak"], m["q_gen_peak"], m["q_mesh_peak"], m["q_light_peak"] = (int(g) for g in q.groups())

    streams = re.findall(r"^\[stream\] chunks=(\d+) draw=(\d+) shadow=\d+ q=(\d+)/(\d+)/(\d+)/(\d+)$",
                         text, re.MULTILINE)
    if not streams:
        raise ReportError(f"{stem}: no [stream] line")
    last = streams[-1]
    m["chunks_last"] = int(last[0])
    m["draw_last"] = int(last[1])
    m["q_load_last"] = int(last[2])
    m["q_gen_last"] = int(last[3])
    m["q_mesh_last"] = int(last[4])
    m["q_light_last"] = int(last[5])
    m["stream_samples"] = len(streams)

    gauge = _search(r"^  arena\.highWaterBytes current=\d+ peak=(\d+)", text, "arena.highWaterBytes", stem)
    # Decimal MB (10^6 bytes), the unit of the Phase A budget table
    # ("Arena high-water | 201.3 MB"); 318_197_512 B prints as 318 MB, not 303 MiB.
    m["arena_peak_mb"] = int(gauge) / 1_000_000.0

    mesh = re.search(
        r"^  mesh\.maskCells=(\d+) aoVertices=(\d+) opaqueVertices=(\d+) opaqueIndices=(\d+) "
        r"waterVertices=(\d+) waterIndices=(\d+)",
        text,
        re.MULTILINE,
    )
    if mesh is None:
        raise ReportError(f"{stem}: cannot find the mesh counters line")
    m["mask_cells"], m["ao_vertices"], m["opaque_vertices"], m["opaque_indices"], m["water_vertices"], m["water_indices"] = (
        int(g) for g in mesh.groups()
    )

    worker_total = 0.0
    for stage in ("TerrainGen", "MeshBuild", "MeshLOD", "LightCache"):
        worker_total += _float(
            rf"^  {stage}\s+n=\d+\s+avgMs=[\d.]+\s+totalMs=([\d.]+)",
            text, f"{stage} totalMs", stem)
    m["worker_total_ms"] = worker_total

    m["staging_failures"] = _int(r"^  staging\.failures total=(\d+)", text, "staging.failures", stem)
    m["pool_rejected"] = _int(r"^  pool\.rejected total=(\d+)", text, "pool.rejected", stem)
    m["score"] = _int(r"^Score: (\d+)", text, "Score", stem)
    return report


def load_reports(directory: Path = REPORTS_DIR) -> list[PassReport]:
    """Load every registered report and reject missing or duplicated passes."""
    reports: list[PassReport] = []
    for stem in sorted(REGISTRY, key=lambda s: REGISTRY[s][0]):
        path = directory / f"{stem}.txt"
        if not path.exists():
            raise ReportError(f"missing raw report: {path.name}")
        reports.append(parse_report(path))
    seen: dict[int, str] = {}
    for report in reports:
        if report.pass_id in seen:
            raise ReportError(f"pass {report.pass_id} duplicated ({seen[report.pass_id]}, {report.stem})")
        seen[report.pass_id] = report.stem
    extras = sorted(p.stem for p in directory.glob("*.txt") if p.stem not in REGISTRY)
    if extras:
        raise ReportError(f"unregistered report(s) in {directory}: {', '.join(extras)}")
    return reports


def contract_verdict(report: PassReport, metric: str) -> str:
    """Classify one metric against the Phase A budgets for this pass's scenario."""
    if metric not in BUDGETS:
        raise ReportError(f"unknown budget '{metric}'")
    soft, hard = BUDGETS[metric]
    try:
        value = report[metric]
    except ReportError:
        return NOT_MEASURED
    if report.scenario != CONTRACT:
        return NOT_APPLICABLE
    if hard is not None and value > hard:
        return HARD
    if soft is not None and value > soft:
        return SOFT
    return PASS


def reference_gap(report: PassReport, metric: str) -> str:
    """Distance to the reference thresholds for the non-contract scenarios."""
    soft, hard = BUDGETS[metric]
    value = report[metric]
    if hard is not None and value > hard:
        return f"{value:.3f} > hard {hard:g}"
    if soft is not None and value > soft:
        return f"{value:.3f} > soft {soft:g}"
    return f"{value:.3f} ≤ soft {soft:g}" if soft is not None else f"{value:.3f}"


def _table(headers: list[str], rows: list[list[str]]) -> str:
    out = ["| " + " | ".join(headers) + " |", "| " + " | ".join(["---"] * len(headers)) + " |"]
    for row in rows:
        out.append("| " + " | ".join(row) + " |")
    return "\n".join(out)


def table_passes(reports: list[PassReport]) -> str:
    rows = []
    for r in reports:
        rows.append([
            str(r.pass_id), str(r.seed), SCENARIO_LABEL[r.scenario],
            f"{r['gpu_avg']:.3f} / {r['gpu_p95']:.3f}",
            f"{r['frame_p95']:.3f} / {r['frame_p99']:.3f}",
            str(int(r["frames_over_33"])),
            f"{r['terrain_gen']:.3f}",
            f"{r['mesh_build']:.3f}",
            f"{r['chunks_peak']} / {r['chunks_last']}",
            str(int(r["indirect_peak"])),
            f"{r['arena_peak_mb']:.0f} MB",
            str(r.lod_jobs),
            f"{r['q_load_last']}/{r['q_gen_last']}/{r['q_mesh_last']}/{r['q_light_last']}",
        ])
    return _table(
        ["Pass", "Seed", "Regime", "GPU avg / p95 (ms)", "Frame p95 / p99 (ms)", ">33.3 ms",
         "TerrainGen (ms)", "MeshBuild (ms)", "Chunks peak / last", "indirect peak", "Arena peak",
         "MeshLOD jobs", "Queue last load/gen/mesh/light"],
        rows,
    )


BUDGET_METRICS = ["gpu_avg", "gpu_p95", "frame_p95", "frame_p99", "terrain_gen", "mesh_build",
                  "arena_peak_mb", "frames_over_33", "staging_failures", "pool_rejected"]


def _budget_label(metric: str) -> str:
    soft, hard = BUDGETS[metric]
    scale = " MB" if metric == "arena_peak_mb" else ""
    left = "—" if soft is None else f"{soft:g}"
    right = "—" if hard is None else f"{hard:g}"
    return f"{left} / {right}{scale}"


def _cell(report: PassReport, metric: str, with_verdict: bool) -> str:
    value = report.metrics.get(metric)
    if value is None:
        return NOT_MEASURED
    if metric == "arena_peak_mb":
        shown = f"{value:.0f}"
    elif isinstance(value, float):
        shown = f"{value:.3f}"
    else:
        shown = str(int(value))
    if not with_verdict:
        return shown
    return f"{shown} {contract_verdict(report, metric)}"


def table_contract(reports: list[PassReport]) -> str:
    """Protocol passes only: every metric carries its Phase A contract verdict."""
    subset = [r for r in reports if r.scenario == CONTRACT]
    headers = ["Metric", "Soft / hard"] + [f"P{r.pass_id}" for r in subset]
    rows = [
        [metric, _budget_label(metric)] + [_cell(r, metric, True) for r in subset]
        for metric in BUDGET_METRICS
    ]
    return _table(headers, rows)


def table_reference(reports: list[PassReport]) -> str:
    """Non-protocol passes: values only, contract verdict is `NOT_APPLICABLE`."""
    subset = [r for r in reports if r.scenario != CONTRACT]
    headers = ["Metric", "Soft / hard"] + [f"P{r.pass_id}" for r in subset]
    rows = [
        [metric, _budget_label(metric)] + [_cell(r, metric, False) for r in subset]
        for metric in BUDGET_METRICS
    ]
    return _table(headers, rows)


def table_reference_gaps(reports: list[PassReport]) -> str:
    """Every non-protocol metric that sits above a reference threshold."""
    lines = []
    for r in reports:
        if r.scenario == CONTRACT:
            continue
        for metric in BUDGET_METRICS:
            if metric not in r.metrics:
                lines.append(f"- P{r.pass_id} {metric}: {NOT_MEASURED}")
                continue
            value = r[metric]
            soft, hard = BUDGETS[metric]
            if hard is not None and value > hard:
                lines.append(f"- P{r.pass_id} `{metric}` = {value:g} > hard cap {hard:g}")
            elif soft is not None and value > soft:
                lines.append(f"- P{r.pass_id} `{metric}` = {value:g} > soft cap {soft:g}")
    return "\n".join(lines) if lines else "No non-protocol metric exceeds a reference threshold."


def table_lod(reports: list[PassReport]) -> str:
    rows = []
    for r in reports:
        rows.append([
            str(r.pass_id), str(r.seed), SCENARIO_LABEL[r.scenario], f"{r.lod_jobs:,}",
            f"{r.lod_avg_ms:.7f}" if r.lod_jobs else "—",
            f"{r.lod_total_ms:.3f}" if r.lod_jobs else "—",
            f"{r.metrics['mesh_lod_stage_total_ms']:.3f}" if r.lod_jobs else "—",
            f"{100.0 * r.lod_total_ms / r['worker_total_ms']:.2f} %" if r.lod_jobs else "—",
        ])
    total_jobs = sum(r.lod_jobs for r in reports)
    total_ms = sum(r.lod_total_ms for r in reports)
    rows.append(["**total**", "", "", f"**{total_jobs:,}**", "—", f"**{total_ms:.3f}**", "—", "—"])
    return _table(
        ["Pass", "Seed", "Scenario", "MeshLOD jobs", "avg ms/job", "Worker total ms",
         "mesh.LOD stage total ms", "Share of worker time"],
        rows,
    )


def table_geometry(reports: list[PassReport]) -> str:
    rows = []
    for r in reports:
        seconds = r.measured_s
        rows.append([
            str(r.pass_id), str(r.seed),
            f"{int(r['opaque_vertices']):,}",
            f"{int(r['opaque_indices']):,}",
            f"{int(r['water_vertices']):,}",
            f"{int(r['water_indices']):,}",
            f"{r['opaque_vertices'] / seconds:,.0f}",
        ])
    return _table(
        ["Pass", "Seed", "opaqueVertices (cumul.)", "opaqueIndices", "waterVertices",
         "waterIndices", "opaque vertices / measured second"],
        rows,
    )


# --------------------------------------------------------------------------- #
# CPU campaign — `test_terrain --analyze-perf` on the validated revision
# --------------------------------------------------------------------------- #

CPU_DIR = Path(__file__).resolve().parent.parent / "docs" / "benchmarks" / "worldgen-v4-cpu"
CPU_SEEDS = (1337, 42, 863251)
CPU_GENERATOR_VERSION = 11
CPU_SCHEMA_VERSION = 2
CPU_QUANTILE_METHOD = "nearest_rank"

#: Rows the Phase A budget table names explicitly; anything else is not adjudicated.
CPU_CONTRACT = "contract"
#: Rows measured with the same reference caps but outside the Phase A row's scope.
CPU_REFERENCE = "reference"


@dataclass(frozen=True)
class CpuCase:
    """One Phase A budget row, bound to the raw case that measures it."""

    key: str
    label: str
    baseline: str          # the v3 figure printed by the Phase A document
    unit: str              # ms/chunk, us/query, ms/map, KiB, MiB
    soft: float | None
    hard: float | None
    source: str            # a JSON case id, "memory:<key>" or "region:<key>:<agg>"
    stat: str = "p95"
    scope: str = CPU_CONTRACT
    #: `median` takes the middle seed (the Phase A convention); `sum` is for a
    #: failure counter, where one non-zero seed must fail the whole row and a
    #: median would hide it.
    aggregate: str = "median"


#: Phase A caps, unchanged (docs/benchmarks/issue-339-worldgen-v3-baseline.md §4).
#: p95 is 2.50 soft / 3.10 hard and p99 is 3.00 soft / 3.75 hard: the two pairs
#: must not be swapped.
CPU_CASES: tuple[CpuCase, ...] = (
    CpuCase("chunk_cold", "Chunk micro cold p50", "1.48 ms", "ms/chunk", 1.85, 2.25,
            "micro_chunk_cold", "p50"),
    CpuCase("chunk_warm", "Chunk micro warm p50", "1.40 ms", "ms/chunk", 1.75, 2.10,
            "micro_chunk_warm", "p50"),
    CpuCase("dispersed_cold_p95", "Dispersed p95 (pass 1, empty cache)", "1.87 ms", "ms/chunk",
            2.50, 3.10, "stream_chunk_dispersed_pass1_empty_cache", "p95"),
    CpuCase("dispersed_cold_p99", "Dispersed p99 (pass 1, empty cache)", "2.26 ms", "ms/chunk",
            3.00, 3.75, "stream_chunk_dispersed_pass1_empty_cache", "p99"),
    CpuCase("dispersed_warm_p95", "Dispersed p95 (pass 2, reused cache)",
            "—", "ms/chunk",
            2.50, 3.10, "stream_chunk_dispersed_pass2_reused_cache", "p95", CPU_REFERENCE),
    CpuCase("dispersed_warm_p99", "Dispersed p99 (pass 2, reused cache)",
            "—", "ms/chunk",
            3.00, 3.75, "stream_chunk_dispersed_pass2_reused_cache", "p99", CPU_REFERENCE),
    CpuCase("point_warm_p50", "Point `getBiomeAt` warm p50", "3.5 µs", "us/query", 6.0, 10.0,
            "micro_point_getBiomeAt_warm", "p50"),
    CpuCase("point_warm_p95", "Point `getBiomeAt` warm p95", "4.2 µs", "us/query", 8.0, 15.0,
            "micro_point_getBiomeAt_warm", "p95"),
    CpuCase("point_cold_p95", "Point `getBiomeAt` cold p95", "58.7 µs", "us/query", 90.0, 150.0,
            "micro_point_getBiomeAt_cold", "p95"),
    CpuCase("dense_cold_p95", "Dense biome map zoom 1.0 p95 (cold)", "9.77 ms", "ms/map",
            16.0, 25.0, "map_biome_256_zoom1.0_dense_cold", "p95"),
    CpuCase("dense_warm_p95", "Dense biome map zoom 1.0 p95 (warm)", "—", "ms/map",
            16.0, 25.0, "map_biome_256_zoom1.0_dense_warm", "p95"),
    CpuCase("tiled_cold_p95", "Tiled biome map zoom 0.10 p95 (cold)", "710.8 ms", "ms/map",
            950.0, 1250.0, "map_biome_256_zoom0.10_tiled_cold", "p95"),
    CpuCase("tiled_warm_p95", "Tiled biome map zoom 0.10 p95 (warm)", "684.8 ms", "ms/map",
            950.0, 1250.0, "map_biome_256_zoom0.10_tiled_warm", "p95"),
    CpuCase("worker_cache", "Worldgen caches per worker", "52 KiB", "KiB", 256.0, 512.0,
            "memory:worldgen_cache_total_per_worker"),
    CpuCase("dense_scratch", "Dedicated dense map scratch cap", "10.16 MiB", "MiB", 14.0, 16.0,
            "memory:biome_region_dense_scratch_cap"),
    CpuCase("peak_rss", "Analyzer process peak RSS", "15.56 MiB", "MiB", None, None,
            "memory:process_peak_rss", scope=CPU_REFERENCE),
    # `region_stats` is where the Phase A §2.3 map protocol aggregates `denseTiles`,
    # `fallbackPixels` and `peakScratchBytes`; all eight map cases carry them.
    CpuCase("fallback_pixels", "Map fallback pixels (all map cases, total)", "0", "count",
            0.0, 0.0, "region:fallback_pixels_total:sum", aggregate="sum"),
    CpuCase("dense_tiles", "Map dense tiles emitted (all map cases, total)", "—", "count",
            None, None, "region:dense_tiles_total:sum", scope=CPU_REFERENCE),
    CpuCase("peak_scratch", "Peak map scratch (max over map cases)", "—", "MiB",
            None, None, "region:peak_scratch_bytes:max", scope=CPU_REFERENCE),
)

CPU_UNIT_LABEL = {"ms/chunk": "ms/chunk", "us/query": "µs/query", "ms/map": "ms/map",
                  "KiB": "KiB", "MiB": "MiB"}
CPU_BYTE_UNIT = {"KiB": 1024.0, "MiB": 1048576.0}
#: Smallest population each statistic may be quoted from.
#: The `--analyze-perf` defaults the Phase A protocol fixes. A report built with any
#: other workload is a different campaign and cannot be compared with the budgets.
CPU_CONFIG = {
    "chunk_grid": 16,
    "dispersed_stride": 31,
    "micro_chunk_samples": 100,
    "point_samples": 500,
    "map_iterations": 20,
    "map_size": 256,
}
#: Samples each case family must carry, from the protocol, per statistic.
CPU_EXPECTED_SAMPLES = {
    "micro_chunk": {"p50": 100, "p95": 100, "p99": 100},
    "micro_point": {"p50": 500, "p95": 500, "p99": 500},
    "stream": {"p50": 256, "p95": 256, "p99": 256},
    "map": {"p50": 20, "p95": 20, "p99": 20},
}
#: A p99 from fewer samples than this is not a percentile: the protocol flags it
#: `p99_representative = false`, and no row may quote it.
CPU_P99_MIN_SAMPLES = 100
#: Region counters the map cases must report, and how they aggregate.
CPU_REGION_KEYS = {
    "fallback_pixels_total": "sum",
    "dense_tiles_total": "sum",
    "peak_scratch_bytes": "max",
}


def _case_family(case_id: str) -> str:
    for family in ("micro_chunk", "micro_point", "stream", "map"):
        if case_id.startswith(family + "_") or case_id.startswith(family):
            return family
    raise ReportError(f"case '{case_id}' belongs to no known family")


def _finite(value: object, label: str, stem: str) -> float:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise ReportError(f"{stem}: {label} is {value!r}, not a number")
    number = float(value)
    if not math.isfinite(number):
        raise ReportError(f"{stem}: {label} is {number!r}, not a finite number")
    return number


@dataclass
class CpuReport:
    """One `--analyze-perf` JSON report, with its identity and workload checked."""

    seed: int
    path: Path
    cases: dict[str, dict]
    memory: dict[str, int]
    config: dict[str, int]

    def statistic(self, spec: CpuCase) -> float:
        """Read one budget row, in the unit the Phase A table prints."""
        if spec.source.startswith("memory:"):
            key = spec.source.split(":", 1)[1]
            if key not in self.memory:
                raise ReportError(f"{self.path.name}: memory counter '{key}' is missing")
            value = _finite(self.memory[key], f"memory counter '{key}'", self.path.name)
            if value <= 0:
                raise ReportError(f"{self.path.name}: memory counter '{key}' is {value}")
            return value / CPU_BYTE_UNIT.get(spec.unit, 1.0)
        if spec.source.startswith("region:"):
            return self._region_counter(spec)
        return self._case_statistic(spec)

    def _region_counter(self, spec: CpuCase) -> float:
        _, key, aggregate = spec.source.split(":", 2)
        if key not in CPU_REGION_KEYS or aggregate != CPU_REGION_KEYS[key]:
            raise ReportError(f"{spec.source}: unknown region counter or aggregation")
        values: list[float] = []
        for case_id, case in self.cases.items():
            if not isinstance(case, dict):
                raise ReportError(f"{self.path.name}: case '{case_id}' is not an object")
            if _case_family(case_id) != "map":
                continue
            stats = case.get("region_stats")
            if not isinstance(stats, dict) or key not in stats:
                raise ReportError(f"{self.path.name}: map case '{case_id}' has no "
                                  f"'region_stats.{key}'")
            raw_value = stats[key]
            if isinstance(raw_value, bool) or not isinstance(raw_value, int):
                raise ReportError(f"{self.path.name}: 'region_stats.{key}' of '{case_id}' "
                                  f"is {raw_value!r}, expected an integer counter")
            if raw_value < 0:
                raise ReportError(f"{self.path.name}: 'region_stats.{key}' of '{case_id}' "
                                  f"is negative ({raw_value})")
            values.append(float(raw_value))
            if not case.get("failed_calls") == 0:
                raise ReportError(f"{self.path.name}: map case '{case_id}' reports "
                                  f"failed_calls={case.get('failed_calls')}")
        if not values:
            raise ReportError(f"{self.path.name}: no map case carries region statistics")
        total = max(values) if aggregate == "max" else float(sum(values))
        if key == "dense_tiles_total":
            if total <= 0:
                raise ReportError(f"{self.path.name}: no dense tile was emitted — the map "
                                  f"cases are empty")
            return total
        if key == "fallback_pixels_total" and total < 0:
            raise ReportError(f"{self.path.name}: negative {key} ({total})")
        return total / CPU_BYTE_UNIT.get(spec.unit, 1.0)

    def _case_statistic(self, spec: CpuCase) -> float:
        case = self.cases.get(spec.source)
        if case is None:
            raise ReportError(f"{self.path.name}: case '{spec.source}' is missing")
        if not isinstance(case, dict):
            raise ReportError(f"{self.path.name}: case '{spec.source}' is not an object")
        unit = case.get("unit", "")
        if unit != spec.unit:
            raise ReportError(f"{self.path.name}: case '{spec.source}' reports {unit!r}, "
                              f"expected {spec.unit!r}")
        failed = case.get("failed_calls")
        if failed != 0:
            raise ReportError(f"{self.path.name}: case '{spec.source}' reports "
                              f"failed_calls={failed!r}, expected 0")
        stats = case.get("stats")
        if not isinstance(stats, dict):
            raise ReportError(f"{self.path.name}: case '{spec.source}' has no 'stats' object")
        raw_count = stats.get("count")
        if isinstance(raw_count, bool) or not isinstance(raw_count, int):
            raise ReportError(f"{self.path.name}: case '{spec.source}' has count={raw_count!r}, "
                              f"expected an integer sample count")
        if raw_count < 0:
            raise ReportError(f"{self.path.name}: case '{spec.source}' has a negative sample "
                              f"count ({raw_count})")
        count = raw_count
        family = _case_family(spec.source)
        expected = CPU_EXPECTED_SAMPLES[family].get(spec.stat)
        if expected is not None and count != expected:
            raise ReportError(f"{self.path.name}: case '{spec.source}' holds {count} sample(s), "
                              f"the protocol fixes {expected}")
        if spec.stat == "p99" and count < CPU_P99_MIN_SAMPLES:
            raise ReportError(f"{self.path.name}: case '{spec.source}' quotes a p99 from "
                              f"{count} sample(s) — below the {CPU_P99_MIN_SAMPLES} the "
                              f"protocol needs for a percentile")
        if spec.stat in ("p95", "p99"):
            flag = case.get(f"{spec.stat}_representative")
            if flag is None:
                raise ReportError(f"{self.path.name}: case '{spec.source}' has no "
                                  f"'{spec.stat}_representative' flag")
            if flag is not True:
                raise ReportError(f"{self.path.name}: case '{spec.source}' marks {spec.stat} "
                                  f"as not representative")
        if spec.stat not in stats:
            raise ReportError(f"{self.path.name}: case '{spec.source}' has no {spec.stat}")
        value = _finite(stats[spec.stat], f"{spec.stat} of '{spec.source}'", self.path.name)
        if spec.unit == "count":
            if value < 0:
                raise ReportError(f"{self.path.name}: case '{spec.source}' has a negative "
                                  f"{spec.stat} ({value})")
            return value
        if value <= 0:
            raise ReportError(f"{self.path.name}: case '{spec.source}' measures {value} "
                              f"{spec.unit} — not a usable measurement")
        return value


def _parse_cpu_report(path: Path, expected_seed: int) -> CpuReport:
    """Parse and validate one `--analyze-perf` JSON report."""
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise ReportError(f"{path.name}: {exc}") from exc
    if not isinstance(data, dict):
        raise ReportError(f"{path.name}: the report is not an object")
    if data.get("seed") != expected_seed:
        raise ReportError(f"{path.name}: declares seed {data.get('seed')!r}, expected {expected_seed}")
    if data.get("generator_version") != CPU_GENERATOR_VERSION:
        raise ReportError(f"{path.name}: generator {data.get('generator_version')!r}, "
                          f"expected {CPU_GENERATOR_VERSION}")
    if data.get("schema_version") != CPU_SCHEMA_VERSION:
        raise ReportError(f"{path.name}: schema {data.get('schema_version')!r}, "
                          f"expected {CPU_SCHEMA_VERSION}")
    if data.get("quantile_method") != CPU_QUANTILE_METHOD:
        raise ReportError(f"{path.name}: quantiles via {data.get('quantile_method')!r}, "
                          f"expected {CPU_QUANTILE_METHOD!r}")
    if data.get("ok") is not True:
        raise ReportError(f"{path.name}: the run did not complete")
    config = data.get("config")
    if not isinstance(config, dict):
        raise ReportError(f"{path.name}: no workload configuration")
    for key, expected in CPU_CONFIG.items():
        if key not in config:
            raise ReportError(f"{path.name}: config.{key} is missing")
        if config[key] != expected:
            raise ReportError(f"{path.name}: config.{key}={config[key]!r}, the Phase A "
                              f"protocol fixes {expected}")
    extra = sorted(set(config) - set(CPU_CONFIG))
    if extra:
        raise ReportError(f"{path.name}: unknown config key(s) {', '.join(extra)} — "
                          f"a different workload cannot be compared with the budgets")
    if not isinstance(data.get("cases"), dict) or not data["cases"]:
        raise ReportError(f"{path.name}: no cases")
    return CpuReport(expected_seed, path, data["cases"], data.get("memory_bytes") or {},
                     {k: int(v) for k, v in config.items()})


#: Repeat CPU reports on the validated revision `a087248` (issue #379).
#: (filename, seed, short column label)
CPU_REPEAT_REGISTRY: tuple[tuple[str, int, str], ...] = (
    ("perf_seed_42_repeat1.json", 42, "42 r1"),
    ("perf_seed_42_repeat2.json", 42, "42 r2"),
    ("perf_seed_42_repeat3.json", 42, "42 r3"),
    ("perf_seed_1337_repeat1.json", 1337, "1337 r1"),
    ("perf_seed_863251_repeat1.json", 863251, "863251 r1"),
)

CPU_REPEAT_CASE_KEYS: tuple[str, ...] = (
    "chunk_cold",
    "chunk_warm",
    "dispersed_cold_p95",
    "dispersed_cold_p99",
    "dispersed_warm_p95",
    "dispersed_warm_p99",
    "dense_cold_p95",
    "tiled_cold_p95",
    "tiled_warm_p95",
    "fallback_pixels",
)


def load_cpu_reports(directory: Path = CPU_DIR) -> dict[int, CpuReport]:
    """Load the three per-seed CPU reports; reject anything that is not them."""
    reports: dict[int, CpuReport] = {}
    for seed in CPU_SEEDS:
        path = directory / f"perf_seed_{seed}.json"
        if not path.exists():
            raise ReportError(f"missing CPU report: {path.name}")
        reports[seed] = _parse_cpu_report(path, seed)
    extras = sorted(p.name for p in directory.glob("perf_seed_*.json")
                    if p.stem.split("_")[-1].isdigit() and int(p.stem.split("_")[-1]) not in CPU_SEEDS)
    if extras:
        raise ReportError(f"unregistered CPU report(s) in {directory}: {', '.join(extras)}")
    return reports


def load_cpu_repeat_reports(directory: Path = CPU_DIR) -> list[tuple[str, CpuReport]]:
    """Load the registered repeat CPU reports for issue #379; reject missing or stray files."""
    registered = {name for name, _, _ in CPU_REPEAT_REGISTRY}
    repeats: list[tuple[str, CpuReport]] = []
    for filename, seed, label in CPU_REPEAT_REGISTRY:
        path = directory / filename
        if not path.exists():
            raise ReportError(f"missing CPU repeat report: {path.name}")
        repeats.append((label, _parse_cpu_report(path, seed)))
    extras = sorted(p.name for p in directory.glob("perf_seed_*_repeat*.json")
                    if p.name not in registered)
    if extras:
        raise ReportError(f"unregistered CPU repeat report(s) in {directory}: {', '.join(extras)}")
    return repeats


def cpu_median(cpu: dict[int, CpuReport], spec: CpuCase) -> float:
    return statistics.median([cpu[seed].statistic(spec) for seed in CPU_SEEDS])


def cpu_aggregate(cpu: dict[int, CpuReport], spec: CpuCase) -> float:
    """The value a row is judged on: the middle seed, or the sum for a counter."""
    values = [cpu[seed].statistic(spec) for seed in CPU_SEEDS]
    return float(sum(values)) if spec.aggregate == "sum" else statistics.median(values)


def classify(value: float, soft: float | None, hard: float | None) -> str:
    """One shared budget classifier for every campaign."""
    if hard is not None and value > hard:
        return HARD
    if soft is not None and value > soft:
        return SOFT
    if soft is None and hard is None:
        return NOT_APPLICABLE
    return PASS


def cpu_value_label(value: float, unit: str) -> str:
    if unit == "count":
        return f"{int(round(value)):,}"
    if unit == "us/query":
        return f"{value:.1f}"
    if unit == "KiB":
        return f"{value:,.1f} KiB"
    if unit == "MiB":
        return f"{value:,.2f} MiB"
    if abs(value) >= 100:
        return f"{value:,.1f}"
    return f"{value:.2f}"


def cpu_cap_label(spec: CpuCase, value: float) -> str:
    if spec.unit == "count":
        return f"{int(round(value)):,}"
    if spec.unit in ("KiB", "MiB"):
        return f"{value:g}"
    if spec.unit == "us/query":
        return f"{value:.1f}"
    if value >= 100:
        return f"{value:,.0f}"
    return f"{value:.2f}"


def cpu_budget_label(spec: CpuCase) -> str:
    if spec.soft is None and spec.hard is None:
        return "— (informational)"
    if spec.soft == 0 and spec.hard == 0:
        return "must stay 0"
    parts = f"{cpu_cap_label(spec, spec.soft)} / {cpu_cap_label(spec, spec.hard)}"
    if spec.unit in ("KiB", "MiB"):
        return f"{parts} {spec.unit}"
    if spec.unit == "us/query":
        return f"{parts} µs"
    return f"{parts} ms"


def cpu_seed_cell(cpu: dict[int, CpuReport], spec: CpuCase, seed: int) -> str:
    return cpu_value_label(cpu[seed].statistic(spec), spec.unit)


def table_cpu(cpu: dict[int, CpuReport]) -> str:
    rows = []
    for spec in CPU_CASES:
        median = cpu_median(cpu, spec)
        aggregate = cpu_aggregate(cpu, spec)
        verdict = classify(aggregate, spec.soft, spec.hard)
        judged = cpu_value_label(aggregate, spec.unit)
        if spec.aggregate != "median":
            judged += f" ({spec.aggregate})"
        rows.append([
            spec.label,
            spec.baseline,
            *[cpu_seed_cell(cpu, spec, seed) for seed in CPU_SEEDS],
            judged,
            cpu_budget_label(spec),
            f"`{verdict}`",
            "contract" if spec.scope == CPU_CONTRACT else "reference",
        ])
    return _table(
        ["Case", "v3 baseline", "seed 1337", "seed 42", "seed 863251", "3-seed median",
         "Soft / hard", "Median verdict", "Scope"],
        rows,
    )


def cpu_exceedances(cpu: dict[int, CpuReport]) -> list[tuple[CpuCase, int, float]]:
    """Every per-seed value above a cap, in document order."""
    found = []
    for spec in CPU_CASES:
        if spec.soft is None and spec.hard is None:
            continue
        for seed in CPU_SEEDS:
            value = cpu[seed].statistic(spec)
            if (spec.hard is not None and value > spec.hard) or \
                    (spec.soft is not None and value > spec.soft):
                found.append((spec, seed, value))
    return found


def table_cpu_exceedances(cpu: dict[int, CpuReport]) -> str:
    rows = []
    for spec, seed, value in cpu_exceedances(cpu):
        rows.append([
            spec.label,
            str(seed),
            cpu_value_label(value, spec.unit),
            cpu_budget_label(spec),
            f"`{classify(value, spec.soft, spec.hard)}`",
            "reference" if spec.scope == CPU_REFERENCE else "contract",
        ])
    if not rows:
        return "No per-seed CPU value exceeds a Phase A cap."
    return _table(["Case", "Seed", "Value", "Soft / hard", "Flag", "Scope"], rows)


def _cpu_repeat_cell(report: CpuReport, spec: CpuCase) -> str:
    value = report.statistic(spec)
    shown = cpu_value_label(value, spec.unit)
    verdict = classify(value, spec.soft, spec.hard)
    if verdict == HARD:
        return f"{shown} `HARD`"
    if verdict == SOFT:
        return f"{shown} `SOFT`"
    return shown


def table_cpu_repeats(cpu: dict[int, CpuReport],
                      repeats: list[tuple[str, CpuReport]] | None = None) -> str:
    if repeats is None:
        repeats = load_cpu_repeat_reports(cpu[CPU_SEEDS[0]].path.parent)
    by_seed: dict[int, list[tuple[str, CpuReport]]] = {seed: [] for seed in CPU_SEEDS}
    for label, report in repeats:
        by_seed.setdefault(report.seed, []).append((label, report))
    columns: list[tuple[str, CpuReport]] = []
    for seed in (42, 1337, 863251):
        columns.append((f"{seed} orig", cpu[seed]))
        columns.extend(by_seed.get(seed, ()))
    spec_by_key = {spec.key: spec for spec in CPU_CASES}
    rows = []
    for key in CPU_REPEAT_CASE_KEYS:
        spec = spec_by_key[key]
        rows.append([
            spec.label,
            cpu_budget_label(spec),
            "contract" if spec.scope == CPU_CONTRACT else "reference",
            *[_cpu_repeat_cell(report, spec) for _, report in columns],
        ])
    return _table(["Case", "Soft / hard", "Scope", *[label for label, _ in columns]], rows)


TABLES = {
    "passes": ("Benchmark passes", table_passes),
    "contract": ("Phase A contract verdicts", table_contract),
    "reference": ("Non-protocol passes against the reference thresholds", table_reference),
    "gaps": ("Reference-threshold exceedances outside the contract", table_reference_gaps),
    "lod": ("LOD activity", table_lod),
    "geometry": ("Cumulative geometry", table_geometry),
}

#: CPU tables take the per-seed CPU reports instead of the GPU passes.
CPU_TABLES = {
    "cpu": ("CPU budgets against the Phase A caps", table_cpu),
    "cpu-exceedances": ("Per-seed CPU values above a cap", table_cpu_exceedances),
    "cpu-repeats": ("CPU repeat campaign on a087248 (issue #379)", table_cpu_repeats),
}
ALL_TABLES = {**TABLES, **CPU_TABLES}


DOC_PATH = Path(__file__).resolve().parent.parent / "docs" / "worldgen-v4-benchmarks.md"
BLOCK_BEGIN = "<!-- BEGIN GENERATED: {name} -->"
BLOCK_END = "<!-- END GENERATED: {name} -->"


def render_blocks(reports: list[PassReport],
                  cpu: dict[int, CpuReport] | None = None) -> dict[str, str]:
    """Every table the report publishes, keyed by its block name."""
    cpu = load_cpu_reports() if cpu is None else cpu
    blocks = {name: builder(reports) for name, (_, builder) in TABLES.items()}
    for name, (_, builder) in CPU_TABLES.items():
        blocks[name] = builder(cpu)
    return blocks


def marker_ranges(text: str) -> dict[str, tuple[int, int]]:
    """Locate every generated block; reject a document whose markers are unusable."""
    ranges: dict[str, tuple[int, int]] = {}
    for name in ALL_TABLES:
        begin = BLOCK_BEGIN.format(name=name)
        end = BLOCK_END.format(name=name)
        if text.count(begin) != 1 or text.count(end) != 1:
            raise ReportError(f"document: markers for '{name}' must appear exactly once")
        start = text.index(begin) + len(begin)
        stop = text.index(end)
        if stop < start:
            raise ReportError(f"document: end marker of '{name}' precedes its begin marker")
        ranges[name] = (start, stop)
    ordered = sorted(ranges.items(), key=lambda item: item[1][0])
    for (name_a, (_, stop_a)), (name_b, (start_b, _)) in zip(ordered, ordered[1:]):
        if start_b < stop_a:
            raise ReportError(f"document: blocks '{name_a}' and '{name_b}' overlap")
    return ranges


def extract_block(document: str, name: str) -> str:
    begin = BLOCK_BEGIN.format(name=name)
    end = BLOCK_END.format(name=name)
    if document.count(begin) != 1 or document.count(end) != 1:
        raise ReportError(f"document: markers for '{name}' must appear exactly once")
    start = document.index(begin) + len(begin)
    stop = document.index(end)
    if stop < start:
        raise ReportError(f"document: end marker of '{name}' precedes its begin marker")
    return document[start:stop].strip("\n")


def verify_document(reports: list[PassReport], path: Path = DOC_PATH,
                    cpu: dict[int, CpuReport] | None = None) -> list[str]:
    """Compare every generated block published in `path` with the reports."""
    text = path.read_text(encoding="utf-8").replace("\r\n", "\n")
    try:
        marker_ranges(text)
    except ReportError as exc:
        return [str(exc)]
    problems = []
    for name, block in render_blocks(reports, cpu).items():
        published = extract_block(text, name)
        if published.strip() != block.strip():
            problems.append(f"{path.name}: block '{name}' does not match the raw reports")
    return problems


def update_document(reports: list[PassReport], path: Path = DOC_PATH,
                    cpu: dict[int, CpuReport] | None = None) -> list[str]:
    """Rewrite every marked block in `path`.

    The document is validated first: a missing, duplicated, inverted or
    overlapping marker raises before anything is written.
    """
    raw = path.read_text(encoding="utf-8")
    newline = "\r\n" if "\r\n" in raw else "\n"
    text = raw.replace("\r\n", "\n")
    ranges = marker_ranges(text)
    blocks = render_blocks(reports, cpu)
    for name in sorted(ranges, key=lambda item: ranges[item][0], reverse=True):
        start, stop = ranges[name]
        text = text[:start] + "\n" + blocks[name].strip("\n") + "\n" + text[stop:]
    path.write_text(text.replace("\n", newline), encoding="utf-8", newline="")
    return sorted(blocks)


def summarize(reports: list[PassReport],
              cpu: dict[int, CpuReport] | None = None,
              repeats: list[tuple[str, CpuReport]] | None = None) -> dict[str, object]:
    cpu = load_cpu_reports() if cpu is None else cpu
    if repeats is None:
        repeats = load_cpu_repeat_reports(cpu[CPU_SEEDS[0]].path.parent)
    lods = [r for r in reports if r.lod_jobs]
    spec_by_key = {spec.key: spec for spec in CPU_CASES}
    return {
        "passes": len(reports),
        "scenarios": {s: sum(1 for r in reports if r.scenario == s) for s in (CONTRACT, EXTENDED, INITIAL_LOAD, SWITCH_1024)},
        "lod": {
            "passes_with_lod": [r.pass_id for r in lods],
            "jobs": sum(r.lod_jobs for r in lods),
            "worker_total_ms": round(sum(r.lod_total_ms for r in lods), 3),
            "avg_ms_per_job": round(sum(r.lod_total_ms for r in lods) / sum(r.lod_jobs for r in lods), 7) if lods else 0.0,
            "contract_passes_without_lod": [r.pass_id for r in reports
                                            if r.scenario == CONTRACT and not r.lod_jobs],
            "passes_without_lod": [r.pass_id for r in reports if not r.lod_jobs],
        },
        "verdicts": {
            f"P{r.pass_id}": {metric: contract_verdict(r, metric) for metric in BUDGETS}
            for r in reports
        },
        "cpu": {
            "seeds": list(CPU_SEEDS),
            "medians": {
                spec.key: {
                    "value": round(cpu_aggregate(cpu, spec), 4),
                    "aggregate": spec.aggregate,
                    "unit": spec.unit,
                    "verdict": classify(cpu_aggregate(cpu, spec), spec.soft, spec.hard),
                    "scope": spec.scope,
                }
                for spec in CPU_CASES
            },
            "exceedances": [
                {"case": spec.key, "seed": seed, "value": round(value, 4),
                 "unit": spec.unit, "verdict": classify(value, spec.soft, spec.hard),
                 "scope": spec.scope}
                for spec, seed, value in cpu_exceedances(cpu)
            ],
            "repeats": {
                label: {
                    key: {
                        "value": round(report.statistic(spec_by_key[key]), 4),
                        "verdict": classify(report.statistic(spec_by_key[key]),
                                            spec_by_key[key].soft, spec_by_key[key].hard),
                    }
                    for key in CPU_REPEAT_CASE_KEYS
                }
                for label, report in repeats
            },
        },
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Audit the WG-J6 benchmark reports")
    parser.add_argument("--dir", type=Path, default=REPORTS_DIR, help="directory holding the raw reports")
    parser.add_argument("--cpu-dir", type=Path, default=CPU_DIR,
                        help="directory holding the --analyze-perf CPU reports")
    parser.add_argument("--json", action="store_true", help="print a machine-readable summary")
    parser.add_argument("--check", action="store_true",
                        help="validate the registry and the published report, then exit")
    parser.add_argument("--table", choices=sorted(ALL_TABLES), action="append",
                        help="print one table (repeatable)")
    parser.add_argument("--doc", type=Path, default=DOC_PATH,
                        help="Markdown report whose generated blocks are verified")
    parser.add_argument("--update-doc", action="store_true",
                        help="rewrite the generated blocks in --doc from the raw reports")
    args = parser.parse_args(argv)
    try:
        return _run(args)
    except (ReportError, OSError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        if args.update_doc:
            print("nothing was written", file=sys.stderr)
        return 2


def _run(args: argparse.Namespace) -> int:
    """Every mode shares one error path: a bad report is an `ERROR:` line, not a traceback."""
    reports = load_reports(args.dir)
    cpu = load_cpu_reports(args.cpu_dir)

    if args.update_doc:
        updated = update_document(reports, args.doc, cpu)
        print(f"updated {len(updated)} block(s) in {args.doc}: {', '.join(sorted(updated))}")
        return 0

    if args.check:
        problems = verify_document(reports, args.doc, cpu)
        if problems:
            for problem in problems:
                print(f"STALE: {problem}", file=sys.stderr)
            print("run --update-doc after reviewing the change, or fix the report by hand",
                  file=sys.stderr)
            return 2
        print(f"OK: {len(reports)} passes, {sum(r.lod_jobs for r in reports)} LOD jobs,",
              f"{len(cpu)} CPU seeds, {len(ALL_TABLES)} published block(s) match {args.doc.name}"
              if args.doc.exists() else f"{len(ALL_TABLES)} blocks (no document to verify)")
        return 0
    if args.json:
        print(json.dumps(summarize(reports, cpu), indent=2, sort_keys=True))
        return 0

    wanted = args.table or list(ALL_TABLES)
    for name in wanted:
        if name in CPU_TABLES:
            title, builder = CPU_TABLES[name]
            payload = builder(cpu)
        else:
            title, builder = TABLES[name]
            payload = builder(reports)
        print(f"\n### {title}\n")
        print(payload)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
