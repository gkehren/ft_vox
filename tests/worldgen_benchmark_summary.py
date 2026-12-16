#!/usr/bin/env python3
"""Parse and audit the WG-J6 benchmark reports (issue #348, PR #373).

The twelve raw reports under `docs/benchmarks/worldgen-v4-wg-j6/` are the source of
truth for every performance number quoted in `docs/worldgen-v4-final.md`. This tool
reads them, classifies each pass against the Phase A budgets and prints Markdown or
JSON, so the report can be regenerated instead of transcribed.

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
import re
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


TABLES = {
    "passes": ("Benchmark passes", table_passes),
    "contract": ("Phase A contract verdicts", table_contract),
    "reference": ("Non-protocol passes against the reference thresholds", table_reference),
    "gaps": ("Reference-threshold exceedances outside the contract", table_reference_gaps),
    "lod": ("LOD activity", table_lod),
    "geometry": ("Cumulative geometry", table_geometry),
}


DOC_PATH = Path(__file__).resolve().parent.parent / "docs" / "worldgen-v4-final.md"
BLOCK_BEGIN = "<!-- BEGIN GENERATED: {name} -->"
BLOCK_END = "<!-- END GENERATED: {name} -->"


def render_blocks(reports: list[PassReport]) -> dict[str, str]:
    """Every table the report publishes, keyed by its block name."""
    return {name: builder(reports) for name, (_, builder) in TABLES.items()}


def marker_ranges(text: str) -> dict[str, tuple[int, int]]:
    """Locate every generated block; reject a document whose markers are unusable."""
    ranges: dict[str, tuple[int, int]] = {}
    for name in TABLES:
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


def marker_ranges(text: str) -> dict[str, tuple[int, int]]:
    """Locate every generated block; reject a document whose markers are unusable."""
    ranges: dict[str, tuple[int, int]] = {}
    for name in TABLES:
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


def verify_document(reports: list[PassReport], path: Path = DOC_PATH) -> list[str]:
    """Compare every generated block published in `path` with the reports."""
    text = path.read_text(encoding="utf-8").replace("\r\n", "\n")
    try:
        marker_ranges(text)
    except ReportError as exc:
        return [str(exc)]
    problems = []
    for name, block in render_blocks(reports).items():
        published = extract_block(text, name)
        if published.strip() != block.strip():
            problems.append(f"{path.name}: block '{name}' does not match the raw reports")
    return problems


def update_document(reports: list[PassReport], path: Path = DOC_PATH) -> list[str]:
    """Rewrite every marked block in `path`.

    The document is validated first: a missing, duplicated, inverted or
    overlapping marker raises before anything is written.
    """
    raw = path.read_text(encoding="utf-8")
    newline = "\r\n" if "\r\n" in raw else "\n"
    text = raw.replace("\r\n", "\n")
    ranges = marker_ranges(text)
    blocks = render_blocks(reports)
    for name in sorted(ranges, key=lambda item: ranges[item][0], reverse=True):
        start, stop = ranges[name]
        text = text[:start] + "\n" + blocks[name].strip("\n") + "\n" + text[stop:]
    path.write_text(text.replace("\n", newline), encoding="utf-8", newline="")
    return sorted(blocks)


def summarize(reports: list[PassReport]) -> dict[str, object]:
    lods = [r for r in reports if r.lod_jobs]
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
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Audit the WG-J6 benchmark reports")
    parser.add_argument("--dir", type=Path, default=REPORTS_DIR, help="directory holding the raw reports")
    parser.add_argument("--json", action="store_true", help="print a machine-readable summary")
    parser.add_argument("--check", action="store_true", help="validate the registry and exit")
    parser.add_argument("--table", choices=sorted(TABLES), action="append", help="print one table (repeatable)")
    parser.add_argument("--doc", type=Path, default=DOC_PATH,
                        help="Markdown report whose generated blocks are verified")
    parser.add_argument("--update-doc", action="store_true",
                        help="rewrite the generated blocks in --doc from the raw reports")
    args = parser.parse_args(argv)

    try:
        reports = load_reports(args.dir)
    except ReportError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2

    if args.update_doc:
        try:
            updated = update_document(reports, args.doc)
        except ReportError as exc:
            print(f"ERROR: {exc}", file=sys.stderr)
            print("nothing was written", file=sys.stderr)
            return 2
        print(f"updated {len(updated)} block(s) in {args.doc}: {', '.join(sorted(updated))}")
        return 0

    if args.check:
        problems = verify_document(reports, args.doc)
        if problems:
            for problem in problems:
                print(f"STALE: {problem}", file=sys.stderr)
            print("run --update-doc after reviewing the change, or fix the report by hand",
                  file=sys.stderr)
            return 2
        print(f"OK: {len(reports)} passes, {sum(r.lod_jobs for r in reports)} LOD jobs,",
              f"{len(TABLES)} published block(s) match {args.doc.name}"
              if args.doc.exists() else f"{len(TABLES)} blocks (no document to verify)")
        return 0
    if args.json:
        print(json.dumps(summarize(reports), indent=2, sort_keys=True))
        return 0

    wanted = args.table or list(TABLES)
    for name in wanted:
        title, builder = TABLES[name]
        print(f"\n### {title}\n")
        print(builder(reports))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
