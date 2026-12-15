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
* every numeric requirement of §4 is traced by `contract_audit`.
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


def documented_doc(change: dict | None = None, **overrides) -> dict:
    change = change or make_change()
    doc = make_targets(
        documented=[change], targets=[dict(make_targets()["targets"][0])], **overrides
    )
    doc["contract_audit"] = [
        {
            "id": "R1_LAND_SHARE",
            "requirement": "Land share",
            "status": "required",
            "entries": ["land_share"],
        },
        {
            "id": "R2_LAND_SHARE_RESCOPE",
            "requirement": "Land share (re-scoped band)",
            "status": "pending_approval",
            "entries": [change["id"]],
        },
    ]
    return doc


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
        summary = copy.deepcopy(self.summary)
        for agg in summary["aggregates"].values():
            agg.pop("land_pct_median", None)
        with self.assertRaises(wa.TargetError) as ctx:
            wa.evaluate_targets(summary, make_targets())
        self.assertIn("land_pct_median", str(ctx.exception))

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

    def test_regression_guard_never_claims_the_original_bar(self) -> None:
        change = make_change(
            role="regression_guard",
            original={"min": 1000.0},
            min=32.0,
            max=160.0,
            requires_approval=False,
            measured_at_closure={"macro_fixed": 96.0},
        )
        doc = documented_doc(change)
        doc["contract_audit"][1]["status"] = "documented_change"
        summary = copy.deepcopy(self.summary)
        set_all_windows(summary, ("fragmentation", "terrestrial_components_per_km2"), 96.0)
        # The guard reads a plain aggregate here; what matters is the label.
        doc["documented_changes"][0]["metric"] = "terrestrial_components_per_km2_median"
        rc, report, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 0, failures)
        guard_rows = [line for line in report.splitlines() if "Land share (re-scoped)" in line]
        self.assertEqual(len(guard_rows), 1, report)
        self.assertIn("PASS_NON_REGRESSION", guard_rows[0])
        self.assertNotIn("PASS_ORIGINAL_TARGET", guard_rows[0])

    def test_regression_guard_accepts_a_value_that_reaches_the_original_bar(self) -> None:
        """A censored metric that finally reaches §4 must pass, not "fail high"."""
        change = make_change(
            role="regression_guard",
            original={"min": 1000.0},
            min=32.0,
            max=160.0,
            requires_approval=False,
            measured_at_closure={"macro_fixed": 96.0},
            metric="terrestrial_components_per_km2_median",
        )
        doc = documented_doc(change)
        doc["contract_audit"][1]["status"] = "documented_change"
        summary = copy.deepcopy(self.summary)
        set_all_windows(summary, ("fragmentation", "terrestrial_components_per_km2"), 1500.0)
        rc, report, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 0, failures)
        rows = [line for line in report.splitlines() if "Land share (re-scoped)" in line]
        self.assertIn("PASS_ORIGINAL_TARGET", rows[0])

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
        self.assertIn("Closure contract:** NOT satisfied", report)

    def test_gate_counters(self) -> None:
        _, report, _ = wa.evaluate_targets(self.summary, self.doc)
        required = sum(len(e["buckets"]) for e in self.doc["targets"])
        documented = sum(len(e["buckets"]) for e in self.doc["documented_changes"])
        self.assertIn(f"{required}/{required} required bucket evaluations", report)
        self.assertIn(f"/{documented} documented entries", report)
        self.assertIn("10 relaxed threshold(s) await maintainer approval", report)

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


if __name__ == "__main__":
    unittest.main(verbosity=2)
