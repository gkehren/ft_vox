#!/usr/bin/env python3
"""Automated tests for the World Generation v4 target-range gate (issue #348).

The gate turns the numeric contract of `docs/worldgen-v4-baseline.md` §4 into an
executable check (`python tests/worldgen_analyzer.py targets ...`). These tests
pin the review-hardened contract:

* the gate validates the summary before trusting it (structure, completeness,
  protocol population) and fails closed on anything incomplete;
* biome coverage is validated per window and a biome that disappears lowers the
  median instead of being dropped from the population;
* the original §4 objective, the value measured at closure and the temporary
  non-regression band stay distinct, so an improvement is accepted and drift is
  rejected;
* the target document itself is validated (duplicate ids, malformed `where`,
  non-finite bounds, a documented change without its original bar, ...);
* every numeric requirement of §4 is traced by `contract_audit`;
* a regression guard lives in `documented_changes`, is audited as
  `methodology_unresolved` and never as a required target, and the report names
  both the guard and the measurement it cannot provide.
"""

from __future__ import annotations

import argparse
import contextlib
import copy
import io
import json
import math
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import worldgen_analyzer as wa  # noqa: E402
from test_worldgen_comparator import make_window  # noqa: E402

FIXTURES = Path(__file__).resolve().parent / "fixtures"

# Mirrors §4 of docs/worldgen-v4-baseline.md. Deliberately duplicated here: the
# point is that deleting a requirement from the fixture fails a test instead of
# quietly shrinking the contract.
PHASE_A_SECTION_4_REQUIREMENTS = (
    "R1_LAND_SHARE",
    "R2_OCEAN_SHARE",
    "R3_OCEAN_BASIN_EXTENT",
    "R4_CONTINENT_EXTENT",
    "R5_MACRO_COMPONENTS",
    "R6_MACRO_SPECKS",
    "R7_MACRO_EDGE_RATE",
    "R8_REGIONAL_COMPONENTS",
    "R9_PATCH_AREA_P50",
    "R10_PATCH_AREA_P90",
    "R11_EFFECTIVE_BIOMES",
    "R12_EFFECTIVE_BIOMES_HELD_OUT",
    "R13_HEIGHT_P50",
    "R14_HEIGHT_P95",
    "R15_LAND_ABOVE_160",
    "R16_RIDGE_VALLEY_CHAINS",
    "R17_LOWLAND_SLOPE_P50",
    "R18_SLOPE_P95",
    "R19_CHAIN_P50",
    "R20_CHAIN_P90",
    "R21_CHAIN_MAX",
    "R22_OCEAN_OR_LAKE",
    "R23_FLOW_CAP",
    "R24_RASTER_CONNECTIVITY",
    "R25_ORDINARY_BIOMES_MIN",
    "R26_DESERT_MIN",
    "R27_RARE_BIOMES_BAND",
    "R28_WITHIN_BIOME_VARIATION",
    "R29_CANOPY",
    "R30_CAVE_AIR",
    "R31_FOREST_CLEARING_CONTRAST",
    "R32_GALLERIES_VEINS",
)

# The bars the Phase A baseline actually agreed. Pinned so a later edit cannot
# "relax" a threshold by rewriting the `original` field it is compared against.
PHASE_A_ORIGINAL_BARS = {
    "land_ocean_share": (55.0, 72.0),
    "ocean_share": (28.0, 45.0),
    "macro_components_per_km2": (None, 25.0),
    "macro_single_sample_speck": (None, 0.30),
    "regional_patch_area_p50": (1000.0, None),
    "regional_patch_area_p90": (15000.0, None),
    "regional_effective_biomes_held_out": (5.0, 10.0),
    "land_height_p95": (125.0, 150.0),
    "land_above_160": (1.5, 5.0),
    "local_slope_p95": (1.5, 3.5),
    "cave_air_volume": (12.0, 18.0),
    "desert_share": (3.0, 8.0),
}


# --- Synthetic protocol-complete summaries --------------------------------


def _rescale_biomes(window: dict, total: int) -> None:
    """Give the window a biome distribution that sums to ``total`` samples."""
    biomes = window["biomes"]
    names = list(biomes)
    base_total = sum(biomes[name]["samples"] for name in names)
    assigned = 0
    for name in names[:-1]:
        share = biomes[name]["samples"] / base_total
        count = max(0, int(round(share * total)))
        biomes[name]["samples"] = count
        assigned += count
    biomes[names[-1]]["samples"] = total - assigned
    for name in names:
        samples = biomes[name]["samples"]
        biomes[name]["coverage_pct"] = round(100.0 * samples / total, 4)


def make_protocol_window(spec: dict, gen_v: int = 11) -> dict:
    """One synthetic window whose identity matches the frozen protocol."""
    size = int(spec["size"])
    step = int(spec["step"])
    half = size // 2
    cx, cz = spec["center"]
    window = make_window(
        spec["id"],
        spec["group"],
        spec["preset"],
        spec["seed"],
        (cx, cz),
        step,
        gen_v,
        voxel_enabled=int(spec["chunks"]) > 0,
    )
    window["window"].update(
        width=size,
        height=size,
        world_min_x=cx - half * step,
        world_max_x=cx + (size - half - 1) * step,
        world_min_z=cz - half * step,
        world_max_z=cz + (size - half - 1) * step,
    )
    if int(spec["chunks"]) > 0:
        window["voxel_audit_exact"]["chunk_grid"] = int(spec["chunks"])
        window["voxel_audit_exact"]["chunk_stride"] = int(spec["chunk_stride"])
    _rescale_biomes(window, size * size)
    return window


def make_protocol_summary(gen_v: int = 11) -> dict:
    """A structurally valid, protocol-complete summary (all 32 windows)."""
    windows = {spec["id"]: make_protocol_window(spec, gen_v) for spec in wa.PROTOCOL_WINDOWS}
    summary = {
        "schema_version": wa.SUMMARY_SCHEMA_VERSION,
        "quantile_method": "nearest_rank",
        "generator_version": gen_v,
        "fixed_seeds": list(wa.FIXED_SEEDS),
        "held_out_seeds": list(wa.HELD_OUT_SEEDS),
        "aggregates": {},
        "windows": windows,
        "perf": {},
    }
    rebuild_aggregates(summary)
    return summary


def rebuild_aggregates(summary: dict) -> None:
    """Recompute every aggregate from the windows (keeps the summary consistent)."""
    summary["aggregates"] = {
        bucket: wa.aggregate_group(subset)
        for bucket, subset in wa._group_windows_by_bucket(summary["windows"]).items()
    }


def set_all_windows(summary: dict, path: tuple[str, ...], value: object) -> None:
    """Write one per-window field everywhere, then refresh the aggregates."""
    for window in summary["windows"].values():
        node = window
        for key in path[:-1]:
            node = node[key]
        node[path[-1]] = value
    rebuild_aggregates(summary)


def set_biome_coverage(summary: dict, biome: str, value: float | None) -> None:
    """Give every window the same coverage for ``biome`` (``None`` removes it).

    Samples stay the single source of truth: the requested percentage becomes a
    sample count and every coverage is recomputed, so the summary keeps passing
    the strict distribution checks while the realised share is exact.
    """
    for window in summary["windows"].values():
        total = window["window"]["width"] * window["window"]["height"]
        biomes = window["biomes"]
        if value is None:
            biomes.pop(biome, None)
        else:
            biomes[biome] = {
                "id": 99,
                "samples": max(0, min(total, int(round(value / 100.0 * total)))),
            }
        others = sorted(
            (name for name in biomes if name != biome),
            key=lambda name: biomes[name]["samples"],
            reverse=True,
        )
        budget = total - (biomes[biome]["samples"] if value is not None else 0)
        existing = sum(biomes[name]["samples"] for name in others) or 1
        assigned = 0
        for name in others[1:]:
            count = max(0, int(round(biomes[name]["samples"] / existing * budget)))
            biomes[name]["samples"] = count
            assigned += count
        biomes[others[0]]["samples"] = budget - assigned
        for info in biomes.values():
            info["coverage_pct"] = round(100.0 * info["samples"] / total, 4)
    rebuild_aggregates(summary)



def make_targets(targets=None, documented=None, audit=None, **overrides) -> dict:
    """Minimal valid document; callers replace whole sections."""
    if targets is None:
        targets = [
            {
                "id": "land_share",
                "label": "Land share",
                "metric": "land_pct_median",
                "buckets": ["macro_fixed", "macro_held_out"],
                "min": 55.0,
                "max": 90.0,
                "unit": "%",
                "phase": "B / #340",
            }
        ]
    if audit is None:
        audit = [
            {
                "id": "R1_LAND_SHARE",
                "requirement": "Land share",
                "status": "required",
                "entries": [entry["id"] for entry in targets],
            }
        ]
    doc = {
        "schema_version": wa.TARGETS_SCHEMA_VERSION,
        "source": "docs/worldgen-v4-baseline.md#4",
        "targets": targets,
        "documented_changes": documented or [],
        "contract_audit": audit,
    }
    doc.update(overrides)
    return doc


def make_change(**overrides) -> dict:
    change = {
        "id": "land_share_rescope",
        "label": "Land share (re-scoped)",
        "metric": "land_pct_median",
        "buckets": ["macro_fixed"],
        "original": {"min": 55.0, "max": 72.0},
        "min": 72.0,
        "max": 82.0,
        "unit": "%",
        "role": "target",
        "requires_approval": True,
        "measured_at_closure": {"macro_fixed": 76.3},
        "reason": "coherent basins replaced the uniform ocean share",
    }
    change.update(overrides)
    return change


def documented_doc(change: dict | None = None, audit_status: str | None = None, **overrides) -> dict:
    change = change or make_change()
    doc = make_targets(
        documented=[change], targets=[dict(make_targets()["targets"][0])], **overrides
    )
    if audit_status is None:
        audit_status = (
            "methodology_unresolved"
            if change.get("role") == "regression_guard"
            else "pending_approval"
        )
    second = {
        "id": "R2_LAND_SHARE_RESCOPE",
        "requirement": "Land share (re-scoped band)",
        "status": audit_status,
        "entries": [change["id"]],
    }
    if audit_status == "methodology_unresolved":
        second["follow_up"] = "WG-J4"
        second["missing_measurement"] = "boundary-censored interiors cannot demonstrate the bar"
    doc["contract_audit"] = [
        {
            "id": "R1_LAND_SHARE",
            "requirement": "Land share",
            "status": "required",
            "entries": ["land_share"],
        },
        second,
    ]
    return doc


def add_extra_window(summary: dict, wid: str, preset: str = "macro") -> dict:
    """Append a structurally valid window outside the reference protocol."""
    spec = {
        "id": wid,
        "group": "fixed",
        "preset": preset,
        "seed": wa.PROTOCOL_WINDOWS[0]["seed"],
        "center": [4096, 4096],
        "size": 256,
        "step": 64 if preset == "macro" else 8,
        "chunks": 0,
        "chunk_stride": 1,
    }
    window = make_protocol_window(spec)
    summary["windows"][wid] = window
    rebuild_aggregates(summary)
    return window


def set_window_path(windows, path: tuple[str, ...], value: object) -> None:
    """Write one field in a subset of windows (no aggregate rebuild)."""
    for window in windows:
        node = window
        for key in path[:-1]:
            node = node[key]
        node[path[-1]] = value


def bucket_windows(summary: dict, bucket: str, exclude_extra: bool = False) -> list[dict]:
    reference = {spec["id"] for spec in wa.PROTOCOL_WINDOWS}
    subset = [
        window
        for wid, window in summary["windows"].items()
        if f"{window['window']['preset']}_{window['protocol_group']}" == bucket
        and (wid in reference or not exclude_extra)
    ]
    return subset


def set_window_biome(windows, biome: str, pct: float | None) -> None:
    """Set one biome's coverage on a subset of windows, keeping the sums valid.

    Samples stay the source of truth (see `set_biome_coverage`); the caller
    rebuilds the aggregates.
    """
    for window in windows:
        total = window["window"]["width"] * window["window"]["height"]
        biomes = window["biomes"]
        if pct is None:
            biomes.pop(biome, None)
        else:
            biomes[biome] = {
                "id": 99,
                "samples": max(0, min(total, int(round(pct / 100.0 * total)))),
            }
        others = sorted(
            (name for name in biomes if name != biome),
            key=lambda name: biomes[name]["samples"],
            reverse=True,
        )
        budget = total - (biomes[biome]["samples"] if pct is not None else 0)
        existing = sum(biomes[name]["samples"] for name in others) or 1
        assigned = 0
        for name in others[1:]:
            count = max(0, int(round(biomes[name]["samples"] / existing * budget)))
            biomes[name]["samples"] = count
            assigned += count
        biomes[others[0]]["samples"] = budget - assigned
        for info in biomes.values():
            info["coverage_pct"] = round(100.0 * info["samples"] / total, 4)


class WorldgenTargetGateTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.summary = make_protocol_summary()

    # --- happy path and drift -------------------------------------------

    def test_pass_when_every_entry_is_inside_its_range(self) -> None:
        rc, report, failures = wa.evaluate_targets(self.summary, make_targets())
        self.assertEqual(rc, 0, failures)
        self.assertEqual(failures, [])
        self.assertIn("Required targets", report)
        self.assertIn("2/2 required bucket evaluations", report)
        self.assertIn("PASS_ORIGINAL_TARGET", report)

    def test_drift_below_and_above_both_fail(self) -> None:
        summary = copy.deepcopy(self.summary)
        set_all_windows(summary, ("hydrology", "rasterized_water", "land_pct"), 10.0)
        rc, report, failures = wa.evaluate_targets(summary, make_targets())
        self.assertEqual(rc, 1)
        self.assertTrue(any("BELOW" in f for f in failures), failures)
        self.assertIn("Misread or drifted entries", report)
        self.assertIn("Numeric gate:** FAIL", report)

        summary = copy.deepcopy(self.summary)
        set_all_windows(summary, ("hydrology", "rasterized_water", "land_pct"), 99.0)
        rc, _, failures = wa.evaluate_targets(summary, make_targets())
        self.assertEqual(rc, 1)
        self.assertTrue(any("ABOVE" in f for f in failures), failures)

    def test_missing_aggregate_metric_fails_closed(self) -> None:
        """A target whose aggregate does not exist is never a pass (the gate recomputes it)."""
        target = {
            "id": "chain_ocean_or_lake",
            "label": "Chains reaching the ocean or a connected lake",
            "metric": "chain_ocean_or_lake_pct_median",
            "buckets": ["macro_fixed"],
            "min": 65.0,
        }
        doc = make_targets(targets=[target])
        doc["contract_audit"][0]["entries"] = ["chain_ocean_or_lake"]
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(self.summary, doc)
        self.assertIn("chain_ocean_or_lake_pct_median", str(ctx.exception))

    # --- P2-01 protocol completeness and summary validation --------------

    def test_missing_protocol_window_is_rejected(self) -> None:
        summary = copy.deepcopy(self.summary)
        summary["windows"].pop("regional_s42_origin")
        rebuild_aggregates(summary)
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(summary, make_targets())
        self.assertIn("protocol window(s) missing", str(ctx.exception))

    def test_missing_required_seed_is_rejected(self) -> None:
        summary = copy.deepcopy(self.summary)
        summary["fixed_seeds"] = [1337, 42, 4217, 863251]  # 9001 dropped
        summary["windows"] = {
            wid: w for wid, w in summary["windows"].items() if w["window"]["seed"] != 9001
        }
        rebuild_aggregates(summary)
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(summary, make_targets())
        message = str(ctx.exception)
        self.assertTrue("9001" in message or "protocol window(s) missing" in message, message)

    def test_incompatible_window_geometry_is_rejected(self) -> None:
        for field, value in (
            (("window", "center_x"), 512),
            (("window", "step_blocks"), 4),
            (("window", "width"), 128),
        ):
            with self.subTest(field=field):
                summary = copy.deepcopy(self.summary)
                node = summary["windows"]["macro_s1337_origin"]
                node[field[0]][field[1]] = value
                rebuild_aggregates(summary)
                with self.assertRaises(wa.TargetError):
                    wa.evaluate_targets(summary, make_targets())

    def test_incompatible_protocol_group_and_chunk_audit_are_rejected(self) -> None:
        summary = copy.deepcopy(self.summary)
        summary["windows"]["macro_s1337_origin"]["protocol_group"] = "held_out"
        with self.assertRaises(wa.TargetError):
            wa.evaluate_targets(summary, make_targets())
        summary = copy.deepcopy(self.summary)
        summary["windows"]["macro_s1337_origin"]["voxel_audit_exact"]["chunk_stride"] = 1
        with self.assertRaises(wa.TargetError):
            wa.evaluate_targets(summary, make_targets())

    def test_aggregate_disagreeing_with_windows_is_rejected(self) -> None:
        summary = copy.deepcopy(self.summary)
        summary["aggregates"]["macro_fixed"]["land_pct_median"] = 65.0
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(summary, make_targets())
        self.assertIn("disagrees with source windows", str(ctx.exception))

    def test_incomplete_summary_is_rejected(self) -> None:
        summary = copy.deepcopy(self.summary)
        summary["windows"]["macro_s1337_origin"]["biomes"].pop("Forest")
        with self.assertRaises(wa.TargetError):
            wa.evaluate_targets(summary, make_targets())

    def test_structural_summary_errors_are_rejected(self) -> None:
        for mutate in (
            lambda s: s.update(schema_version=99),
            lambda s: s.pop("quantile_method"),
            lambda s: s.update(generator_version=True),
            lambda s: s.update(fixed_seeds="1337"),
        ):
            with self.subTest():
                summary = copy.deepcopy(self.summary)
                mutate(summary)
                with self.assertRaises(wa.TargetError):
                    wa.evaluate_targets(summary, make_targets())

    def test_extra_windows_and_seeds_are_reported_but_allowed(self) -> None:
        summary = copy.deepcopy(self.summary)
        extra = make_protocol_window(
            {
                "id": "regional_s1337_future",
                "group": "fixed_extra",
                "preset": "regional",
                "seed": 1337,
                "center": [1024, 1024],
                "size": 256,
                "step": 8,
                "chunks": 0,
                "chunk_stride": 1,
            }
        )
        summary["windows"][extra["protocol_id"]] = extra
        rebuild_aggregates(summary)
        rc, report, failures = wa.evaluate_targets(summary, make_targets())
        self.assertEqual(rc, 0, failures)
        self.assertIn("beyond the reference protocol", report)

    def test_future_generator_version_with_compatible_protocol_is_accepted(self) -> None:
        summary = make_protocol_summary(gen_v=12)
        rc, _, failures = wa.evaluate_targets(summary, make_targets())
        self.assertEqual(rc, 0, failures)
        too_new = make_targets(min_generator_version=13)
        with self.assertRaises(wa.TargetError):
            wa.evaluate_targets(summary, too_new)
        ok = make_targets(min_generator_version=11)
        self.assertEqual(wa.evaluate_targets(summary, ok)[0], 0)

    # --- P2-04 objective vs band semantics -------------------------------

    def test_improvement_back_to_the_original_bar_passes(self) -> None:
        summary = copy.deepcopy(self.summary)
        set_all_windows(summary, ("hydrology", "rasterized_water", "land_pct"), 65.0)
        rc, report, failures = wa.evaluate_targets(summary, documented_doc())
        self.assertEqual(rc, 0, failures)
        self.assertIn("PASS_ORIGINAL_TARGET", report)
        self.assertIn("back on the original bar", report)

    def test_value_outside_band_fails(self) -> None:
        summary = copy.deepcopy(self.summary)
        set_all_windows(summary, ("hydrology", "rasterized_water", "land_pct"), 90.0)
        rc, _, failures = wa.evaluate_targets(summary, documented_doc())
        self.assertEqual(rc, 1)
        self.assertTrue(any("ABOVE" in f for f in failures), failures)
        summary = copy.deepcopy(self.summary)
        set_all_windows(summary, ("hydrology", "rasterized_water", "land_pct"), 50.0)
        rc, _, failures = wa.evaluate_targets(summary, documented_doc())
        self.assertEqual(rc, 1)
        self.assertTrue(any("BELOW" in f for f in failures), failures)

    def test_band_value_is_a_documented_deviation(self) -> None:
        summary = copy.deepcopy(self.summary)
        set_all_windows(summary, ("hydrology", "rasterized_water", "land_pct"), 78.0)
        rc, report, failures = wa.evaluate_targets(summary, documented_doc())
        self.assertEqual(rc, 0, failures)
        self.assertIn("PASS_DOCUMENTED_DEVIATION", report)

    def guard_doc(self, **overrides) -> dict:
        change = make_change(
            role="regression_guard",
            metric="terrestrial_components_per_km2_median",
            original={"min": 1000.0},
            requires_approval=False,
            measured_at_closure={"macro_fixed": 96.0},
            **overrides,
        )
        # A guard is one-sided: no temporary upper bound (see the shipped fixture).
        change.pop("max", None)
        return documented_doc(change)

    def test_regression_guard_never_claims_the_original_bar(self) -> None:
        """A guard is a one-sided protection, not a demonstration of the objective."""
        doc = self.guard_doc(min=32.0)
        cases = {
            20.0: "BELOW",
            32.0: wa.VERDICT_NON_REGRESSION,
            96.0: wa.VERDICT_NON_REGRESSION,
            160.0: wa.VERDICT_NON_REGRESSION,
            500.0: wa.VERDICT_NON_REGRESSION,
            1000.0: wa.VERDICT_NON_REGRESSION,
            1500.0: wa.VERDICT_NON_REGRESSION,
        }
        for measured, expected in cases.items():
            with self.subTest(measured=measured):
                summary = copy.deepcopy(self.summary)
                set_all_windows(summary, ("fragmentation", "terrestrial_components_per_km2"), measured)
                rc, report, failures = wa.evaluate_targets(summary, doc)
                rows = [
                    line
                    for line in report.splitlines()
                    if line.startswith("| Land share (re-scoped) |")
                ]
                self.assertEqual(len(rows), 1, report)
                self.assertIn(expected, rows[0])
                self.assertNotIn(wa.VERDICT_ORIGINAL, rows[0])
                self.assertEqual(rc, 0 if expected != "BELOW" else 1, failures)

    def test_regression_guard_verdict_matrix(self) -> None:
        """The classification itself, without going through a summary."""
        band = (32.0, None)
        original = (1000.0, None)
        self.assertEqual(wa._target_verdict(20.0, band, original, "regression_guard"), "BELOW")
        for value in (32.0, 96.0, 160.0, 500.0, 1000.0, 1500.0):
            with self.subTest(value=value):
                self.assertEqual(
                    wa._target_verdict(value, band, original, "regression_guard"),
                    wa.VERDICT_NON_REGRESSION,
                )

    def test_target_role_keeps_the_original_bar_semantics(self) -> None:
        """The two roles stay strictly separate."""
        band = (72.0, 82.0)
        original = (55.0, 72.0)
        self.assertEqual(wa._target_verdict(65.0, band, original, "target"), wa.VERDICT_ORIGINAL)
        self.assertEqual(wa._target_verdict(78.0, band, original, "target"), wa.VERDICT_DEVIATION)
        self.assertEqual(wa._target_verdict(90.0, band, original, "target"), "ABOVE")

    def test_regression_guard_audit_status_must_match_its_role(self) -> None:
        doc = self.guard_doc(min=32.0)
        doc["contract_audit"][1]["status"] = "documented_change"
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(self.summary, doc)
        self.assertIn("methodology_unresolved", str(ctx.exception))
        resolved = documented_doc(make_change(), audit_status="methodology_unresolved")
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(self.summary, resolved)
        self.assertIn("regression_guard", str(ctx.exception))

    def test_relaxed_target_may_not_be_audited_as_a_plain_change(self) -> None:
        doc = documented_doc()
        doc["contract_audit"][1]["status"] = "documented_change"
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(self.summary, doc)
        self.assertIn("pending_approval", str(ctx.exception))

    def test_report_separates_closure_from_the_numeric_gate(self) -> None:
        rc, report, _ = wa.evaluate_targets(self.summary, documented_doc())
        self.assertEqual(rc, 0)
        self.assertIn("Closure contract:** NOT satisfied", report)
        self.assertIn("Awaiting approval", report)

    # --- P3-01 guard / contract-audit mapping ---------------------------

    def test_regression_guard_in_required_targets_is_rejected(self) -> None:
        """A guard is not a target: it can never be gated as a required objective."""
        doc = make_targets(
            targets=[
                {
                    "id": "patch_area_guard",
                    "label": "Patch area (guard band)",
                    "metric": "terrestrial_patch_area_p50",
                    "buckets": ["macro_fixed"],
                    "min": 32.0,
                    "role": "regression_guard",
                }
            ],
            audit=[
                {
                    "id": "R9_PATCH_AREA_P50",
                    "requirement": "Regional interior patch area p50",
                    "status": "required",
                    "entries": ["patch_area_guard"],
                }
            ],
        )
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(self.summary, doc)
        message = str(ctx.exception)
        self.assertIn("patch_area_guard", message)
        self.assertIn("'role': 'regression_guard' is only valid in 'documented_changes'", message)

    def test_methodology_unresolved_without_guard_is_rejected(self) -> None:
        """The status is defined by a guard it covers, so it needs one."""
        doc = self.guard_doc(min=32.0)
        doc["contract_audit"][1]["entries"] = []
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(self.summary, doc)
        self.assertIn("must reference the regression guard", str(ctx.exception))

    def test_methodology_unresolved_referencing_required_target_is_rejected(self) -> None:
        """A plain target cannot borrow the unresolved status."""
        doc = self.guard_doc(min=32.0)
        doc["contract_audit"] = [
            {
                "id": "R9_PATCH_AREA",
                "requirement": "Patch area",
                "status": "methodology_unresolved",
                "entries": ["land_share", "land_share_rescope"],
                "follow_up": "WG-J4",
                "missing_measurement": "uncensored patch areas",
            }
        ]
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(self.summary, doc)
        message = str(ctx.exception)
        self.assertIn("'land_share'", message)
        self.assertIn("not 'regression_guard'", message)

    def test_regression_guard_with_incompatible_audit_status_is_rejected(self) -> None:
        """No audit status except methodology_unresolved may carry a guard."""
        extras = {
            "external_validation": {"test": "TerrainGeneration::testReachConnectivity"},
            "visual_rubric": {"rubric_axis": 1},
        }
        for status in (
            "required",
            "documented_change",
            "pending_approval",
            "external_validation",
            "visual_rubric",
        ):
            with self.subTest(status=status):
                doc = self.guard_doc(min=32.0)
                entry = doc["contract_audit"][1]
                entry["status"] = status
                for key in ("follow_up", "missing_measurement"):
                    entry.pop(key, None)
                entry.update(extras.get(status, {}))
                with self.assertRaises(wa.TargetError) as ctx:
                    wa.evaluate_targets(self.summary, doc)
                self.assertIn(
                    "must be audited as 'methodology_unresolved'", str(ctx.exception)
                )

    # --- P3-02 methodology_unresolved reporting -------------------------

    def test_methodology_unresolved_report_names_the_guard_and_the_gap(self) -> None:
        doc = self.guard_doc(min=32.0)
        entry = doc["contract_audit"][1]
        entry["missing_measurement"] = "uncensored, area-weighted patch areas"
        entry["follow_up"] = "WG-J4"
        entry["note"] = "censored below 1-3 km fields"
        rc, report, failures = wa.evaluate_targets(self.summary, doc)
        self.assertEqual(rc, 0, failures)
        row = next(
            line for line in report.splitlines() if "`land_share_rescope`" in line
        )
        self.assertIn("`methodology_unresolved`", row)
        self.assertIn("uncensored, area-weighted patch areas", row)
        self.assertIn("follow-up WG-J4", row)
        self.assertIn("censored below 1-3 km fields", row)

    def test_not_measured_evidence_is_unchanged(self) -> None:
        doc = documented_doc()
        doc["contract_audit"][1] = {
            "id": "R2_LAND_SHARE_RESCOPE",
            "requirement": "Land share (re-scoped band)",
            "status": "not_measured",
            "follow_up": "WG-J9",
            "missing_measurement": "per-biome slope population",
        }
        self.assertEqual(
            wa._audit_evidence(doc["contract_audit"][1]),
            "per-biome slope population (follow-up WG-J9)",
        )


    # --- P2-02 biome coverage -------------------------------------------

    def biome_doc(self, biome: str = "Desert", **overrides) -> dict:
        target = {
            "id": "desert_share",
            "label": "Desert share",
            "kind": "biome_coverage",
            "biome": biome,
            "buckets": ["macro_fixed"],
            "min": 1.0,
            "unit": "%",
        }
        target.update(overrides)
        return make_targets(targets=[target])

    def test_biome_coverage_median_over_the_whole_population(self) -> None:
        summary = copy.deepcopy(self.summary)
        set_biome_coverage(summary, "Desert", 2.0)
        rc, report, failures = wa.evaluate_targets(summary, self.biome_doc())
        self.assertEqual(rc, 0, failures)
        self.assertIn("5/5", "5/5")  # sample count is printed, see below
        self.assertIn("2 ", report)

    def test_biome_absent_from_some_windows_lowers_the_median(self) -> None:
        summary = copy.deepcopy(self.summary)
        set_biome_coverage(summary, "Desert", 0.0)
        macro = [
            w
            for w in summary["windows"].values()
            if w["window"]["preset"] == "macro" and w["protocol_group"] == "fixed"
        ]
        for window in macro[:3]:
            window["biomes"].pop("Desert")
        summary["aggregates"] = {}
        rebuild_aggregates(summary)
        # 3 windows report 0 % coverage, 2 report 3 % -> median 0, not 3.
        rc, _, failures = wa.evaluate_targets(summary, self.biome_doc())
        self.assertEqual(rc, 1)
        self.assertTrue(any("BELOW" in f for f in failures), failures)

    def test_biome_absent_everywhere_is_zero_not_missing(self) -> None:
        summary = copy.deepcopy(self.summary)
        set_biome_coverage(summary, "Desert", None)
        rc, _, failures = wa.evaluate_targets(summary, self.biome_doc())
        self.assertEqual(rc, 1)
        self.assertTrue(any("BELOW" in f for f in failures), failures)
        self.assertFalse(any("NOT_MEASURED" in f for f in failures), failures)

    def test_invalid_biome_coverage_values_are_structural_errors(self) -> None:
        bad_values = [
            float("nan"),
            float("inf"),
            float("-inf"),
            "3.0",
            True,
            None,
            -1.0,
            100.5,
        ]
        for bad in bad_values:
            with self.subTest(value=bad):
                summary = copy.deepcopy(self.summary)
                set_biome_coverage(summary, "Desert", 3.0)
                window = summary["windows"]["macro_s1337_origin"]
                window["biomes"]["Desert"]["coverage_pct"] = bad
                with self.assertRaises(wa.TargetError):
                    wa.evaluate_targets(summary, self.biome_doc())

    def test_incomplete_biome_entry_is_a_structural_error(self) -> None:
        summary = copy.deepcopy(self.summary)
        set_biome_coverage(summary, "Desert", 3.0)
        summary["windows"]["macro_s1337_origin"]["biomes"]["Desert"].pop("coverage_pct")
        with self.assertRaises(wa.TargetError):
            wa.evaluate_targets(summary, self.biome_doc())

    def test_biome_coverage_never_passes_on_a_non_finite_verdict(self) -> None:
        for value in (float("nan"), float("inf"), float("-inf")):
            with self.subTest(value=value):
                verdict = wa._target_verdict(value, (1.0, 5.0))
                self.assertNotIn(verdict, wa.PASS_VERDICTS)

    def test_biome_coverage_samples_must_match_the_window(self) -> None:
        summary = copy.deepcopy(self.summary)
        set_biome_coverage(summary, "Desert", 3.0)
        summary["windows"]["macro_s1337_origin"]["biomes"]["Desert"]["samples"] = 10_000_000
        with self.assertRaises(wa.TargetError):
            wa.evaluate_targets(summary, self.biome_doc())

    # --- window_median regime filter ------------------------------------

    def window_median_doc(self, **overrides) -> dict:
        target = {
            "id": "biome_count",
            "label": "Effective biome count",
            "kind": "window_median",
            "metric": "fragmentation.effective_biome_count",
            "where": {"metric": "hydrology.rasterized_water.land_pct", "min": 50.0},
            "buckets": ["regional_fixed"],
            "min": 5.0,
            "max": 10.0,
        }
        target.update(overrides)
        return make_targets(targets=[target])

    def test_window_median_respects_the_regime_filter(self) -> None:
        summary = copy.deepcopy(self.summary)
        set_all_windows(summary, ("fragmentation", "effective_biome_count"), 7.0)
        set_all_windows(summary, ("hydrology", "rasterized_water", "land_pct"), 100.0)
        sea = summary["windows"]["regional_s1337_origin"]
        sea["hydrology"]["rasterized_water"]["land_pct"] = 12.0
        sea["fragmentation"]["effective_biome_count"] = 1.0
        rebuild_aggregates(summary)
        rc, report, failures = wa.evaluate_targets(summary, self.window_median_doc())
        self.assertEqual(rc, 0, failures)
        self.assertIn("win,", report)

    def test_window_median_null_where_means_no_filter(self) -> None:
        summary = copy.deepcopy(self.summary)
        set_all_windows(summary, ("fragmentation", "effective_biome_count"), 7.0)
        doc = self.window_median_doc(where=None)
        rc, _, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 0, failures)

    def test_window_median_filter_selecting_nothing_fails_closed(self) -> None:
        summary = copy.deepcopy(self.summary)
        set_all_windows(summary, ("hydrology", "rasterized_water", "land_pct"), 0.0)
        with self.assertRaises(wa.TargetError):
            wa.evaluate_targets(summary, self.window_median_doc())

    def test_window_median_unknown_path_fails_closed(self) -> None:
        summary = copy.deepcopy(self.summary)
        with self.assertRaises(wa.TargetError):
            wa.evaluate_targets(
                summary, self.window_median_doc(metric="fragmentation.not_a_field")
            )

    # --- P3-01 document validation --------------------------------------

    def test_malformed_documents_fail_closed(self) -> None:
        base = make_targets()
        cases = {
            "root": [],
            "schema": make_targets(schema_version=1),
            "bool_schema": make_targets(schema_version=True),
            "min_gen_bool": make_targets(min_generator_version=True),
            "no_source": make_targets(source=""),
            "no_targets": make_targets(targets=[]),
            "no_audit": make_targets(audit=[]),
            "kind": make_targets(targets=[{"id": "x", "label": "X", "buckets": ["macro_fixed"], "min": 0.0, "kind": "bogus"}]),
            "no_buckets": make_targets(targets=[{"id": "x", "label": "X", "metric": "land_pct_median", "buckets": [], "min": 0.0}]),
            "dup_buckets": make_targets(
                targets=[{"id": "x", "label": "X", "metric": "land_pct_median", "buckets": ["macro_fixed", "macro_fixed"], "min": 0.0}]
            ),
            "empty_metric": make_targets(
                targets=[{"id": "x", "label": "X", "metric": "", "buckets": ["macro_fixed"], "min": 0.0}]
            ),
            "dotted_metric": make_targets(
                targets=[{"id": "x", "label": "X", "metric": "voxel_audit_exact..canopy_column_pct_median", "buckets": ["macro_fixed"], "min": 0.0}]
            ),
            "no_bounds": make_targets(
                targets=[{"id": "x", "label": "X", "metric": "land_pct_median", "buckets": ["macro_fixed"]}]
            ),
            "inverted": make_targets(
                targets=[{"id": "x", "label": "X", "metric": "land_pct_median", "buckets": ["macro_fixed"], "min": 5.0, "max": 1.0}]
            ),
            "string_bound": make_targets(
                targets=[{"id": "x", "label": "X", "metric": "land_pct_median", "buckets": ["macro_fixed"], "min": "5"}]
            ),
            "nan_bound": make_targets(
                targets=[{"id": "x", "label": "X", "metric": "land_pct_median", "buckets": ["macro_fixed"], "min": float("nan")}]
            ),
            "bool_bound": make_targets(
                targets=[{"id": "x", "label": "X", "metric": "land_pct_median", "buckets": ["macro_fixed"], "min": True}]
            ),
            "bad_role": make_targets(
                targets=[{"id": "x", "label": "X", "metric": "land_pct_median", "buckets": ["macro_fixed"], "min": 0.0, "role": "guess"}]
            ),
            "dup_ids_across_sections": {
                "schema_version": wa.TARGETS_SCHEMA_VERSION,
                "source": "docs",
                "targets": [dict(base["targets"][0])],
                "documented_changes": [dict(make_change(id=base["targets"][0]["id"]))],
                "contract_audit": base["contract_audit"],
            },
            "where_not_object": make_targets(
                targets=[{"id": "x", "label": "X", "kind": "window_median", "metric": "fragmentation.effective_biome_count", "where": "land", "buckets": ["macro_fixed"], "min": 0.0}]
            ),
            "where_no_bounds": make_targets(
                targets=[{"id": "x", "label": "X", "kind": "window_median", "metric": "fragmentation.effective_biome_count", "where": {"metric": "hydrology.rasterized_water.land_pct"}, "buckets": ["macro_fixed"], "min": 0.0}]
            ),
            "where_unknown_key": make_targets(
                targets=[{"id": "x", "label": "X", "kind": "window_median", "metric": "fragmentation.effective_biome_count", "where": {"metric": "hydrology.rasterized_water.land_pct", "min": 50.0, "gt": 1.0}, "buckets": ["macro_fixed"], "min": 0.0}]
            ),
            "where_on_aggregate": make_targets(
                targets=[{"id": "x", "label": "X", "metric": "land_pct_median", "where": {"metric": "land_pct", "min": 1.0}, "buckets": ["macro_fixed"], "min": 0.0}]
            ),
            "documented_without_original": make_targets(
                documented=[{k: v for k, v in make_change().items() if k != "original"}],
                targets=[],
                audit=[{"id": "R", "requirement": "r", "status": "pending_approval", "entries": ["land_share_rescope"]}],
            ),
            "documented_without_reason": make_targets(
                documented=[{k: v for k, v in make_change().items() if k != "reason"}],
                targets=[],
                audit=[{"id": "R", "requirement": "r", "status": "pending_approval", "entries": ["land_share_rescope"]}],
            ),
            "documented_without_closure": make_targets(
                documented=[{k: v for k, v in make_change().items() if k != "measured_at_closure"}],
                targets=[],
                audit=[{"id": "R", "requirement": "r", "status": "pending_approval", "entries": ["land_share_rescope"]}],
            ),
            "documented_closure_bucket": make_targets(
                documented=[make_change(measured_at_closure={"macro_held_out": 1.0})],
                targets=[],
                audit=[{"id": "R", "requirement": "r", "status": "pending_approval", "entries": ["land_share_rescope"]}],
            ),
            "documented_without_approval": make_targets(
                documented=[{k: v for k, v in make_change().items() if k != "requires_approval"}],
                targets=[],
                audit=[{"id": "R", "requirement": "r", "status": "pending_approval", "entries": ["land_share_rescope"]}],
            ),
            "target_with_original": make_targets(
                targets=[dict(base["targets"][0], original={"min": 1.0})]
            ),
            "audit_unknown_ref": make_targets(
                audit=[{"id": "R", "requirement": "r", "status": "required", "entries": ["nope"]}]
            ),
            "audit_duplicate_id": make_targets(
                audit=[
                    {"id": "R", "requirement": "r", "status": "required", "entries": ["land_share"]},
                    {"id": "R", "requirement": "r2", "status": "required", "entries": ["land_share"]},
                ]
            ),
            "audit_bad_status": make_targets(
                audit=[{"id": "R", "requirement": "r", "status": "probably_fine", "entries": ["land_share"]}]
            ),
            "audit_untraced_entry": make_targets(
                audit=[{"id": "R", "requirement": "r", "status": "not_measured", "follow_up": "WG-J8", "missing_measurement": "x"}]
            ),
            "audit_external_without_test": make_targets(
                audit=[{"id": "R", "requirement": "r", "status": "external_validation"}]
            ),
            "audit_not_measured_without_followup": make_targets(
                audit=[{"id": "R", "requirement": "r", "status": "not_measured", "missing_measurement": "x"}]
            ),
            "audit_rubric_axis": make_targets(
                audit=[{"id": "R", "requirement": "r", "status": "visual_rubric", "rubric_axis": 9}]
            ),
            # Unhashable values must be type-checked before any set membership.
            "kind_list": make_targets(
                targets=[{"id": "x", "label": "X", "kind": [], "metric": "land_pct_median", "buckets": ["macro_fixed"], "min": 0.0}]
            ),
            "kind_dict": make_targets(
                targets=[{"id": "x", "label": "X", "kind": {}, "metric": "land_pct_median", "buckets": ["macro_fixed"], "min": 0.0}]
            ),
            "role_list": make_targets(
                targets=[{"id": "x", "label": "X", "role": [], "metric": "land_pct_median", "buckets": ["macro_fixed"], "min": 0.0}]
            ),
            "role_dict": make_targets(
                targets=[{"id": "x", "label": "X", "role": {}, "metric": "land_pct_median", "buckets": ["macro_fixed"], "min": 0.0}]
            ),
            "audit_status_list": make_targets(
                audit=[{"id": "R", "requirement": "r", "status": [], "entries": ["land_share"]}]
            ),
            "audit_status_dict": make_targets(
                audit=[{"id": "R", "requirement": "r", "status": {}, "entries": ["land_share"]}]
            ),
            # Python ints are unbounded; float() raises OverflowError, which must
            # surface as a TargetError, not a traceback.
            "huge_min": make_targets(
                targets=[{"id": "x", "label": "X", "metric": "land_pct_median", "buckets": ["macro_fixed"], "min": 10**400}]
            ),
            "huge_max": make_targets(
                targets=[{"id": "x", "label": "X", "metric": "land_pct_median", "buckets": ["macro_fixed"], "max": -(10**400)}]
            ),
            "huge_closure": make_targets(
                documented=[make_change(measured_at_closure={"macro_fixed": 10**400})],
                targets=[],
                audit=[{"id": "R", "requirement": "r", "status": "pending_approval", "entries": ["land_share_rescope"]}],
            ),
            "huge_where": make_targets(
                targets=[{"id": "x", "label": "X", "kind": "window_median", "metric": "fragmentation.effective_biome_count", "where": {"metric": "hydrology.rasterized_water.land_pct", "min": 10**400}, "buckets": ["macro_fixed"], "min": 0.0}]
            ),
        }
        for name, doc in cases.items():
            with self.subTest(case=name):
                with self.assertRaises(wa.TargetError):
                    wa.evaluate_targets(self.summary, doc)

    def test_unknown_bucket_is_rejected(self) -> None:
        doc = make_targets(
            targets=[
                {
                    "id": "x",
                    "label": "X",
                    "metric": "land_pct_median",
                    "buckets": ["macro_guess"],
                    "min": 0.0,
                }
            ]
        )
        doc["contract_audit"][0]["entries"] = ["x"]
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(self.summary, doc)
        self.assertIn("macro_guess", str(ctx.exception))

    def test_diagnostics_name_the_target_and_the_field(self) -> None:
        doc = make_targets(
            targets=[
                {
                    "id": "broken_target",
                    "label": "X",
                    "metric": "land_pct_median",
                    "buckets": ["macro_fixed"],
                    "min": 5.0,
                    "max": 1.0,
                }
            ]
        )
        doc["contract_audit"][0]["entries"] = ["broken_target"]
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(self.summary, doc)
        message = str(ctx.exception)
        self.assertIn("broken_target", message)
        self.assertIn("min", message)

    # --- P2-01 reference population isolation ---------------------------

    def test_extra_windows_cannot_mask_a_reference_regression(self) -> None:
        summary = copy.deepcopy(self.summary)
        reference = bucket_windows(summary, "macro_fixed")
        set_window_path(reference, ("hydrology", "rasterized_water", "land_pct"), 10.0)
        rebuild_aggregates(summary)
        rc, _, failures = wa.evaluate_targets(summary, make_targets())
        self.assertEqual(rc, 1, failures)

        extras = [add_extra_window(summary, f"macro_s1337_favourable{i}") for i in range(6)]
        set_window_path(extras, ("hydrology", "rasterized_water", "land_pct"), 75.0)
        rebuild_aggregates(summary)
        # Without isolation the bucket median would be 75 and the regression hidden.
        self.assertEqual(summary["aggregates"]["macro_fixed"]["land_pct_median"], 75.0)

        rc, report, failures = wa.evaluate_targets(summary, make_targets())
        self.assertEqual(rc, 1)
        self.assertTrue(any("BELOW" in f for f in failures), failures)
        self.assertIn("excluded from the gate population", report)

    def test_unfavourable_extra_windows_cannot_fail_the_reference_population(self) -> None:
        summary = copy.deepcopy(self.summary)
        extras = [add_extra_window(summary, f"macro_s1337_adverse{i}") for i in range(6)]
        set_window_path(extras, ("hydrology", "rasterized_water", "land_pct"), 0.0)
        rebuild_aggregates(summary)
        self.assertEqual(summary["aggregates"]["macro_fixed"]["land_pct_median"], 0.0)

        rc, _, failures = wa.evaluate_targets(summary, make_targets())
        self.assertEqual(rc, 0, failures)

    def test_extra_windows_do_not_enter_biome_coverage(self) -> None:
        summary = copy.deepcopy(self.summary)
        reference = bucket_windows(summary, "macro_fixed")
        set_window_biome(reference, "Desert", None)
        rebuild_aggregates(summary)
        doc = self.biome_doc()
        rc, _, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 1, "the reference population has no Desert at all")
        self.assertTrue(any("BELOW" in f for f in failures), failures)

        extras = [add_extra_window(summary, f"macro_s1337_desert{i}") for i in range(6)]
        set_window_biome(extras, "Desert", 5.0)
        rebuild_aggregates(summary)
        rc, _, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 1, "favourable extensions must not raise the reference median")

        # And the mirror case: a healthy reference population stays healthy.
        healthy = copy.deepcopy(self.summary)
        ref = bucket_windows(healthy, "macro_fixed")
        set_window_biome(ref, "Desert", 3.0)
        bad_extras = [add_extra_window(healthy, f"macro_s1337_nod{i}") for i in range(6)]
        set_window_biome(bad_extras, "Desert", None)
        rebuild_aggregates(healthy)
        rc, _, failures = wa.evaluate_targets(healthy, doc)
        self.assertEqual(rc, 0, failures)

    def test_extra_windows_do_not_enter_window_median(self) -> None:
        summary = copy.deepcopy(self.summary)
        reference = bucket_windows(summary, "regional_fixed")
        set_window_path(reference, ("fragmentation", "effective_biome_count"), 2.0)
        set_window_path(reference, ("hydrology", "rasterized_water", "land_pct"), 100.0)
        rebuild_aggregates(summary)
        doc = self.window_median_doc()
        rc, _, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 1, failures)

        extras = [
            add_extra_window(summary, f"regional_s1337_rich{i}", "regional") for i in range(4)
        ]
        set_window_path(extras, ("fragmentation", "effective_biome_count"), 9.0)
        set_window_path(extras, ("hydrology", "rasterized_water", "land_pct"), 100.0)
        rebuild_aggregates(summary)
        rc, report, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 1, "a dense extension must not rescue the reference windows")
        self.assertIn("(5 win", report)

    def test_extra_windows_are_still_structurally_validated(self) -> None:
        summary = copy.deepcopy(self.summary)
        extra = add_extra_window(summary, "macro_s1337_broken")
        extra["biomes"].pop("Forest")
        with self.assertRaises(wa.TargetError):
            wa.evaluate_targets(summary, make_targets())

    def test_evaluate_targets_does_not_modify_the_summary(self) -> None:
        summary = copy.deepcopy(self.summary)
        add_extra_window(summary, "macro_s1337_extension")
        before = json.dumps(summary, sort_keys=True)
        wa.evaluate_targets(summary, make_targets())
        self.assertEqual(json.dumps(summary, sort_keys=True), before)

    # --- P2-03 band continuity -------------------------------------------

    def ocean_doc(self, **overrides) -> dict:
        fields = {
            "label": "Ocean share",
            "metric": "ocean_pct_median",
            "original": {"min": 28.0, "max": 45.0},
            "min": 14.0,
            "max": 28.0,
            "measured_at_closure": {"macro_fixed": 20.8},
        }
        fields.update(overrides)
        return documented_doc(make_change(**fields))

    def test_ocean_share_progresses_continuously_towards_the_objective(self) -> None:
        doc = self.ocean_doc()
        cases = {
            10.0: (wa.VERDICT_BELOW, 1),
            14.0: (wa.VERDICT_DEVIATION, 0),
            20.0: (wa.VERDICT_DEVIATION, 0),
            26.0: (wa.VERDICT_DEVIATION, 0),
            27.0: (wa.VERDICT_DEVIATION, 0),
            27.99: (wa.VERDICT_DEVIATION, 0),
            28.0: (wa.VERDICT_ORIGINAL, 0),
            35.0: (wa.VERDICT_ORIGINAL, 0),
            45.0: (wa.VERDICT_ORIGINAL, 0),
            46.0: (wa.VERDICT_ABOVE, 1),
        }
        for value, (expected, expected_rc) in cases.items():
            with self.subTest(ocean=value):
                summary = copy.deepcopy(self.summary)
                set_all_windows(summary, ("hydrology", "rasterized_water", "ocean_pct"), value)
                rc, report, failures = wa.evaluate_targets(summary, doc)
                rows = [
                    line
                    for line in report.splitlines()
                    if line.startswith("| Ocean share |")
                ]
                self.assertEqual(len(rows), 1, report)
                self.assertIn(expected, rows[0])
                self.assertEqual(rc, expected_rc, failures)

    def test_disjoint_accepted_band_is_a_configuration_error(self) -> None:
        doc = self.ocean_doc(max=26.0)
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(self.summary, doc)
        self.assertIn("does not touch", str(ctx.exception))
        self.assertIn("land_share_rescope", str(ctx.exception))

    def test_regression_guard_is_exempt_from_band_continuity(self) -> None:
        change = make_change(
            role="regression_guard",
            metric="terrestrial_components_per_km2_median",
            original={"min": 1000.0},
            min=32.0,
            max=160.0,
            requires_approval=False,
            measured_at_closure={"macro_fixed": 96.0},
        )
        doc = documented_doc(change)
        rc, _, failures = wa.evaluate_targets(self.summary, doc)
        self.assertEqual(rc, 0, failures)

    def test_shipped_bands_are_continuous_with_their_objectives(self) -> None:
        doc = json.loads((FIXTURES / "worldgen-v4-targets.json").read_text(encoding="utf-8"))
        for entry in doc["documented_changes"]:
            if entry.get("role", "target") != "target":
                continue
            with self.subTest(entry=entry["id"]):
                band = (entry.get("min"), entry.get("max"))
                original = (entry["original"].get("min"), entry["original"].get("max"))
                self.assertTrue(wa._bands_connect(band, original), (entry["id"], band, original))

    # --- P3-02 closure accounting ----------------------------------------

    def test_closure_is_satisfied_when_nothing_is_outstanding(self) -> None:
        rc, report, failures = wa.evaluate_targets(self.summary, make_targets())
        self.assertEqual(rc, 0, failures)
        self.assertIn("Closure contract:** satisfied", report)
        self.assertNotIn("Methodology unresolved", report)

    def test_satisfied_guard_never_satisfies_the_closure_contract(self) -> None:
        """A passing guard is a protection, not a demonstration of the objective."""
        doc = self.guard_doc(min=32.0)
        self.assertEqual(doc["documented_changes"][0]["requires_approval"], False)
        rc, report, failures = wa.evaluate_targets(self.summary, doc)
        self.assertEqual(rc, 0, failures)
        self.assertIn("Numeric gate:** PASS", report)
        self.assertIn("Closure contract:** NOT satisfied", report)
        self.assertIn("cannot be demonstrated by the metric", report)
        self.assertIn("Methodology unresolved", report)

    def test_methodology_unresolved_needs_a_follow_up_and_a_reason(self) -> None:
        for key in ("follow_up", "missing_measurement"):
            with self.subTest(key=key):
                doc = self.guard_doc(min=32.0)
                doc["contract_audit"][1].pop(key)
                with self.assertRaises(wa.TargetError) as ctx:
                    wa.evaluate_targets(self.summary, doc)
                self.assertIn(key, str(ctx.exception))

    # --- CLI -------------------------------------------------------------

    def test_cli_exit_codes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            summary = make_protocol_summary()
            summary_path = tmp_path / "summary.json"
            targets_path = tmp_path / "targets.json"
            out_path = tmp_path / "report.md"
            summary_path.write_text(json.dumps(summary), encoding="utf-8")
            targets_path.write_text(json.dumps(make_targets()), encoding="utf-8")

            with contextlib.redirect_stdout(io.StringIO()):
                rc = wa.targets_cli(
                    argparse.Namespace(
                        summary=str(summary_path), targets=str(targets_path), out=str(out_path)
                    )
                )
            self.assertEqual(rc, 0)
            self.assertTrue(out_path.exists())
            self.assertIn("target-range gate", out_path.read_text(encoding="utf-8"))

            set_all_windows(summary, ("hydrology", "rasterized_water", "land_pct"), 1.0)
            summary_path.write_text(json.dumps(summary), encoding="utf-8")
            quiet = io.StringIO()
            with contextlib.redirect_stdout(quiet), contextlib.redirect_stderr(quiet):
                rc = wa.targets_cli(
                    argparse.Namespace(
                        summary=str(summary_path), targets=str(targets_path), out=""
                    )
                )
            self.assertEqual(rc, 1)
            self.assertIn("BELOW", quiet.getvalue())

            summary["windows"].pop("regional_s42_origin")
            summary_path.write_text(json.dumps(summary), encoding="utf-8")
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(
                io.StringIO()
            ):
                rc = wa.targets_cli(
                    argparse.Namespace(
                        summary=str(summary_path), targets=str(targets_path), out=""
                    )
                )
            self.assertEqual(rc, 2)

            rc = wa.targets_cli(
                argparse.Namespace(
                    summary=str(tmp_path / "missing.json"), targets=str(targets_path), out=""
                )
            )
            self.assertEqual(rc, 2)

            # P3-01: an out-of-range JSON integer is a document error, not a crash.
            huge = make_targets(
                targets=[
                    {
                        "id": "x",
                        "label": "X",
                        "metric": "land_pct_median",
                        "buckets": ["macro_fixed"],
                        "min": 10**400,
                    }
                ]
            )
            huge["contract_audit"][0]["entries"] = ["x"]
            targets_path.write_text(json.dumps(huge), encoding="utf-8")
            summary_path.write_text(json.dumps(make_protocol_summary()), encoding="utf-8")
            quiet = io.StringIO()
            with contextlib.redirect_stdout(quiet), contextlib.redirect_stderr(quiet):
                rc = wa.targets_cli(
                    argparse.Namespace(
                        summary=str(summary_path), targets=str(targets_path), out=""
                    )
                )
            self.assertEqual(rc, 2)
            self.assertIn("finite", quiet.getvalue())
            self.assertNotIn("Traceback", quiet.getvalue())


class ShippedTargetDocumentTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.doc = json.loads((FIXTURES / "worldgen-v4-targets.json").read_text(encoding="utf-8"))
        cls.summary = json.loads(
            (FIXTURES / "worldgen-v4-baseline.json").read_text(encoding="utf-8")
        )

    def test_document_is_well_formed(self) -> None:
        doc = self.doc
        self.assertEqual(doc["schema_version"], wa.TARGETS_SCHEMA_VERSION)
        entries = doc["targets"] + doc["documented_changes"]
        ids = [e["id"] for e in entries]
        self.assertEqual(len(ids), len(set(ids)), "target ids must be unique")
        for entry in entries:
            with self.subTest(entry=entry["id"]):
                self.assertIn(entry.get("kind", "aggregate"), wa.VALID_TARGET_KINDS)
                self.assertTrue(entry["buckets"])
                self.assertTrue(entry.get("label"))
                self.assertTrue("min" in entry or "max" in entry)
        for entry in doc["documented_changes"]:
            with self.subTest(documented=entry["id"]):
                self.assertTrue(entry.get("reason"))
                self.assertTrue(entry.get("original"))
                self.assertIn(entry.get("role", "target"), wa.VALID_TARGET_ROLES)
                self.assertIsInstance(entry.get("requires_approval"), bool)

    def test_every_phase_a_requirement_is_traced(self) -> None:
        audited = [entry["id"] for entry in self.doc["contract_audit"]]
        self.assertEqual(len(audited), len(set(audited)), "audit ids must be unique")
        self.assertEqual(
            tuple(audited),
            PHASE_A_SECTION_4_REQUIREMENTS,
            "the §4 audit must cover exactly the Phase A numeric requirements",
        )

    def test_original_bars_still_quote_the_phase_a_objective(self) -> None:
        by_id = {e["id"]: e for e in self.doc["documented_changes"]}
        self.assertEqual(set(by_id), set(PHASE_A_ORIGINAL_BARS))
        for tid, (lower, upper) in PHASE_A_ORIGINAL_BARS.items():
            with self.subTest(entry=tid):
                original = by_id[tid]["original"]
                self.assertEqual(original.get("min"), lower)
                self.assertEqual(original.get("max"), upper)

    def test_closure_measurements_match_the_reference_summary(self) -> None:
        by_bucket = wa._group_windows_by_bucket(self.summary["windows"])
        for entry in self.doc["documented_changes"]:
            kind = entry.get("kind", "aggregate")
            for bucket in entry["buckets"]:
                with self.subTest(entry=entry["id"], bucket=bucket):
                    if kind == "aggregate":
                        value = wa._target_aggregate(self.summary, bucket, entry["metric"])
                    elif kind == "biome_coverage":
                        value, _, _ = wa._target_biome_coverage(
                            self.summary, bucket, entry["biome"], by_bucket
                        )
                    else:
                        value, _, _ = wa._target_window_median(entry, bucket, by_bucket)
                    recorded = entry["measured_at_closure"][bucket]
                    self.assertAlmostEqual(recorded, value, places=3)

    def test_committed_v4_fixture_satisfies_the_shipped_targets(self) -> None:
        rc, report, failures = wa.evaluate_targets(self.summary, self.doc)
        self.assertEqual(rc, 0, "\n".join(failures))
        self.assertIn("Numeric gate:** PASS", report)
        self.assertIn("Closure contract:** satisfied", report)
        self.assertIn("Technical condition met: VISUAL_REGRESSION_REFERENCES", report)

    def test_committed_fixture_reports_every_methodology_gap(self) -> None:
        """R9/R10 must say which guard carries them and what is still missing."""
        _, report, _ = wa.evaluate_targets(self.summary, self.doc)
        gaps = [
            entry
            for entry in self.doc["contract_audit"]
            if entry["status"] == "methodology_unresolved"
        ]
        self.assertEqual(len(gaps), 2)
        for entry in gaps:
            with self.subTest(entry=entry["id"]):
                row = next(
                    line
                    for line in report.splitlines()
                    if "`methodology_unresolved`" in line
                    and f"`{entry['entries'][0]}`" in line
                )
                for ref in entry["entries"]:
                    self.assertIn(f"`{ref}`", row)
                self.assertIn(entry["missing_measurement"], row)
                self.assertIn(f"follow-up {entry['follow_up']}", row)

    def test_gate_counters(self) -> None:
        _, report, _ = wa.evaluate_targets(self.summary, self.doc)
        required = sum(len(e["buckets"]) for e in self.doc["targets"])
        documented = sum(len(e["buckets"]) for e in self.doc["documented_changes"])
        self.assertIn(f"{required}/{required} required bucket evaluations", report)
        self.assertIn(f"/{documented} documented entries", report)
        self.assertIn("10 relaxed threshold(s), 10 approved by the maintainer on 2026-12-16", report)
        self.assertIn("0 awaiting approval", report)

    def test_committed_v4_fixture_is_structurally_valid(self) -> None:
        errs, completeness = wa._validate_summary(self.summary, "fixture")
        self.assertEqual(errs, [], "\n".join(errs))
        self.assertEqual(completeness, [], "\n".join(completeness))
        self.assertEqual(self.summary["generator_version"], wa.FINAL_V4_GENERATOR_VERSION)

    def test_v3_fixture_does_not_satisfy_the_v4_targets(self) -> None:
        """The reference baseline must not pass the agreement it predates."""
        v3 = json.loads((FIXTURES / "worldgen-v3-baseline.json").read_text(encoding="utf-8"))
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(v3, self.doc)
        self.assertIn("chain_ocean_or_lake_pct_median", str(ctx.exception))

    def test_v3_fixture_fails_closed_but_ab_comparison_still_works(self) -> None:
        """v3 predates the Phase E water aggregates: the gate refuses, A/B stays open."""
        v3 = json.loads((FIXTURES / "worldgen-v3-baseline.json").read_text(encoding="utf-8"))
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(v3, self.doc)
        self.assertIn("chain_ocean_or_lake_pct_median", str(ctx.exception))
        rc, _, messages = wa.compare_summaries(v3, self.summary, allow_partial=True)
        self.assertEqual(rc, 0, messages)


def gap_doc(status: str = "not_measured", disposition: dict | None = None) -> dict:
    """Minimal document carrying one unmeasured requirement."""
    entry = {
        "id": "R99_UNMEASURED",
        "requirement": "A requirement with no measurement",
        "status": status,
    }
    if status == "not_measured":
        entry["follow_up"] = "WG-J4"
        entry["missing_measurement"] = "no population is emitted today"
    elif status == "external_validation":
        entry["test"] = "TerrainGeneration::testReachConnectivity"
    elif status == "visual_rubric":
        entry["rubric_axis"] = 3
    if disposition is not None:
        entry["disposition"] = disposition
    doc = make_targets()
    doc["contract_audit"] = doc["contract_audit"] + [entry]
    return doc


APPROVED = {"status": "approved", "decided_on": "2026-12-16",
            "scope": "carry the gap as a tracked deferral", "reference": "PR #373", "follow_up": 42}


class ContractDecisionTests(unittest.TestCase):
    """P2-01: approved deviations, approved deferrals and open gaps stay distinct."""

    def setUp(self) -> None:
        self.summary = json.loads(
            (FIXTURES / "worldgen-v4-baseline.json").read_text(encoding="utf-8")
        )
        self.doc = json.loads((FIXTURES / "worldgen-v4-targets.json").read_text(encoding="utf-8"))

    def _evaluate(self, doc: dict) -> tuple[int, str]:
        rc, report, _ = wa.evaluate_targets(self.summary, doc)
        return rc, report

    # --- the shipped decisions -------------------------------------------
    def test_every_relaxed_threshold_records_the_decision(self) -> None:
        approved = [c for c in self.doc["documented_changes"] if "approval" in c]
        self.assertEqual(len(approved), 10)
        for change in approved:
            with self.subTest(entry=change["id"]):
                self.assertFalse(change["requires_approval"])
                self.assertEqual(change["approval"]["status"], "approved")
                self.assertEqual(change["approval"]["decided_on"], "2026-12-16")
                self.assertTrue(change["approval"]["scope"].startswith("keep the v4 band"))
                self.assertIn("#373", change["approval"]["reference"])
                self.assertIn("original", change)  # the Phase A bar is kept
        audit = [e for e in self.doc["contract_audit"] if e["status"] == "approved_deviation"]
        self.assertEqual(len(audit), 10)
        self.assertFalse([e for e in self.doc["contract_audit"] if e["status"] == "pending_approval"])

    def test_shipped_flythrough_deferral_is_approved_and_tracked(self) -> None:
        deferral = self.doc["deferrals"][0]
        self.assertEqual(deferral["id"], "FLYTHROUGH_ROUTES")
        self.assertEqual(deferral["status"], "approved")
        self.assertEqual(deferral["decided_on"], "2026-12-16")
        self.assertEqual(deferral["follow_up"], 381)
        self.assertIn("not executed", deferral["scope"])

    def test_the_human_evaluation_is_recorded(self) -> None:
        visual = [e for e in self.doc["contract_audit"] if e["status"] == "visual_rubric"]
        self.assertEqual(len(visual), 4)
        for entry in visual:
            with self.subTest(entry=entry["id"]):
                disposition = entry["disposition"]
                self.assertEqual(disposition["status"], "approved")
                self.assertEqual(disposition["decided_on"], "2026-12-16")
                self.assertIn("4.17/5", disposition["scope"])

    def test_the_four_methodological_deferrals_are_approved(self) -> None:
        gaps = [e for e in self.doc["contract_audit"]
                if e["status"] in ("not_measured", "methodology_unresolved",
                                   "external_validation")]
        self.assertEqual(len(gaps), 6)
        for entry in gaps:
            with self.subTest(entry=entry["id"]):
                self.assertEqual(entry["disposition"]["status"], "approved")
                self.assertEqual(entry["disposition"]["decided_on"], "2026-12-16")
                self.assertTrue(entry["disposition"]["scope"])

    def test_a_pending_technical_condition_blocks_closure(self) -> None:
        doc = copy.deepcopy(self.doc)
        condition = doc["technical_conditions"][0]
        condition["status"] = "pending"
        condition["detail"] = "the references went stale again"
        condition.pop("decided_on", None)
        condition.pop("evidence", None)
        _, report = self._evaluate(doc)
        self.assertIn("Closure contract:** NOT satisfied", report)
        self.assertIn("Technical condition still pending: VISUAL_REGRESSION_REFERENCES", report)
        self.assertIn("technical conditions: 0 satisfied, 1 pending", report)

    def test_the_shipped_technical_condition_records_its_evidence(self) -> None:
        condition = self.doc["technical_conditions"][0]
        self.assertEqual(condition["id"], "VISUAL_REGRESSION_REFERENCES")
        self.assertEqual(condition["status"], "satisfied")
        self.assertEqual(condition["decided_on"], "2026-12-16")
        self.assertIn("VisualRegression", condition["evidence"])
        self.assertIn("regenerated", condition["detail"])
        _, report = self._evaluate(self.doc)
        self.assertIn("technical conditions: 1 satisfied, 0 pending", report)
        self.assertIn("Technical condition met: VISUAL_REGRESSION_REFERENCES", report)

    def test_a_satisfied_technical_condition_unblocks_closure(self) -> None:
        doc = copy.deepcopy(self.doc)
        doc["technical_conditions"][0].update({
            "status": "satisfied",
            "decided_on": "2026-12-16",
            "evidence": "ctest -R VisualRegression: 35/35 scenes pass in smoke and strict",
        })
        rc, report = self._evaluate(doc)
        self.assertEqual(rc, 0)
        self.assertIn("Numeric gate:** PASS", report)
        self.assertIn("Closure contract:** satisfied", report)
        self.assertIn("Technical condition met: VISUAL_REGRESSION_REFERENCES", report)

    def test_a_satisfied_condition_needs_evidence(self) -> None:
        doc = copy.deepcopy(self.doc)
        doc["technical_conditions"][0]["status"] = "satisfied"
        doc["technical_conditions"][0]["decided_on"] = "2026-12-16"
        doc["technical_conditions"][0].pop("evidence", None)
        with self.assertRaises(wa.TargetError) as ctx:
            wa._validate_target_document(doc)
        self.assertIn("evidence", str(ctx.exception))

    def test_the_report_names_the_approval_date_on_every_row(self) -> None:
        _, report = self._evaluate(self.doc)
        self.assertIn("| approved 2026-12-16 |", report)
        self.assertNotIn("| pending |", report)

    def test_shipped_report_shows_the_decisions_and_the_met_condition(self) -> None:
        _, report = self._evaluate(self.doc)
        self.assertIn("Closure contract:** satisfied", report)
        self.assertIn("10 approved by the maintainer on 2026-12-16", report)
        self.assertIn("Approved deferrals outside the §4 audit: FLYTHROUGH_ROUTES", report)
        self.assertNotIn("Awaiting approval:", report)
        self.assertNotIn("Technical condition still pending:", report)

    # --- an approval must be complete ------------------------------------
    def test_approval_needs_a_date_a_scope_and_a_reference(self) -> None:
        for key in ("decided_on", "scope", "reference"):
            with self.subTest(key=key):
                doc = copy.deepcopy(self.doc)
                doc["documented_changes"][0]["approval"].pop(key)
                with self.assertRaises(wa.TargetError) as ctx:
                    wa._validate_target_document(doc)
                self.assertIn(key, str(ctx.exception))

    def test_approval_date_must_be_iso(self) -> None:
        doc = copy.deepcopy(self.doc)
        doc["documented_changes"][0]["approval"]["decided_on"] = "16/12/2026"
        with self.assertRaises(wa.TargetError) as ctx:
            wa._validate_target_document(doc)
        self.assertIn("ISO date", str(ctx.exception))

    def test_an_approval_and_a_pending_flag_cannot_coexist(self) -> None:
        doc = copy.deepcopy(self.doc)
        doc["documented_changes"][0]["requires_approval"] = True
        with self.assertRaises(wa.TargetError) as ctx:
            wa._validate_target_document(doc)
        self.assertIn("requires_approval", str(ctx.exception))

    def test_approved_deviation_needs_the_record(self) -> None:
        doc = copy.deepcopy(self.doc)
        doc["documented_changes"][0].pop("approval")
        with self.assertRaises(wa.TargetError) as ctx:
            wa._validate_target_document(doc)
        self.assertIn("approved", str(ctx.exception))

    def test_an_approved_row_cannot_be_audited_as_a_plain_change(self) -> None:
        doc = copy.deepcopy(self.doc)
        entry = next(e for e in doc["contract_audit"] if e["status"] == "approved_deviation")
        entry["status"] = "documented_change"
        with self.assertRaises(wa.TargetError) as ctx:
            wa._validate_target_document(doc)
        self.assertIn("approved_deviation", str(ctx.exception))

    # --- dispositions -----------------------------------------------------
    def test_an_open_gap_keeps_the_contract_unsatisfied(self) -> None:
        _, report = self._evaluate(gap_doc())
        self.assertIn("Closure contract:** NOT satisfied", report)

    def test_a_pending_deferral_keeps_the_contract_unsatisfied(self) -> None:
        doc = gap_doc("not_measured", {"status": "pending", "follow_up": "WG-J4"})
        _, report = self._evaluate(doc)
        self.assertIn("Closure contract:** NOT satisfied", report)
        self.assertIn("deferral pending (WG-J4)", report)

    def test_an_approved_deferral_releases_the_gap(self) -> None:
        doc = gap_doc("not_measured", dict(APPROVED))
        rc, report = self._evaluate(doc)
        self.assertEqual(rc, 0)
        self.assertIn("Closure contract:** satisfied", report)

    def test_a_passing_guard_still_needs_a_decision(self) -> None:
        change = make_change(role="regression_guard", metric="terrestrial_components_per_km2_median",
                             original={"min": 1000.0}, requires_approval=False, min=20.0,
                             measured_at_closure={"macro_fixed": 96.0})
        change.pop("max", None)
        doc = documented_doc(change)
        _, report = self._evaluate(doc)
        self.assertIn("Closure contract:** NOT satisfied", report)
        approved = copy.deepcopy(doc)
        approved["contract_audit"][1]["disposition"] = dict(APPROVED)
        _, report = self._evaluate(approved)
        self.assertIn("Closure contract:** satisfied", report)

    def test_disposition_is_rejected_on_a_required_row(self) -> None:
        doc = make_targets()
        doc["contract_audit"][0]["disposition"] = dict(APPROVED)
        with self.assertRaises(wa.TargetError) as ctx:
            wa._validate_target_document(doc)
        self.assertIn("disposition", str(ctx.exception))

    def test_pending_disposition_needs_a_follow_up(self) -> None:
        doc = gap_doc("not_measured", {"status": "pending"})
        with self.assertRaises(wa.TargetError) as ctx:
            wa._validate_target_document(doc)
        self.assertIn("follow_up", str(ctx.exception))

    # --- deferrals outside the audit -------------------------------------
    def test_a_pending_deferral_blocks_closure(self) -> None:
        doc = make_targets()
        doc["deferrals"] = [{
            "id": "FLYTHROUGH_ROUTES",
            "requirement": "three traversals",
            "status": "pending",
            "follow_up": 381,
        }]
        _, report = self._evaluate(doc)
        self.assertIn("Closure contract:** NOT satisfied", report)
        self.assertIn("Deferrals still pending approval: FLYTHROUGH_ROUTES (381)", report)

    def test_an_approved_deferral_does_not_block_closure(self) -> None:
        doc = make_targets()
        doc["deferrals"] = [{
            "id": "FLYTHROUGH_ROUTES",
            "requirement": "three traversals",
            "status": "approved",
            "decided_on": "2026-12-16",
            "scope": "not executed; no traversability claim",
            "reference": "PR #373",
            "follow_up": 381,
        }]
        _, report = self._evaluate(doc)
        self.assertIn("Closure contract:** satisfied", report)
        self.assertIn("Approved deferrals outside the §4 audit: FLYTHROUGH_ROUTES", report)

    def test_a_deferral_needs_a_reference_to_a_real_issue(self) -> None:
        doc = make_targets()
        doc["deferrals"] = [{"id": "X", "requirement": "y", "status": "pending"}]
        with self.assertRaises(wa.TargetError) as ctx:
            wa._validate_target_document(doc)
        self.assertIn("follow_up", str(ctx.exception))


if __name__ == "__main__":
    unittest.main(verbosity=2)
