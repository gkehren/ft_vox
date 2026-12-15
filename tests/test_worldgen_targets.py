#!/usr/bin/env python3
"""Automated unit tests for the World Generation v4 target-range gate (issue #348).

The gate turns the numeric agreement of `docs/worldgen-v4-baseline.md` §4 into
an executable check (`python tests/worldgen_analyzer.py targets ...`). These
tests pin the contract: valid candidates pass, drift fails loudly, malformed
input never turns into a silent pass, and the committed v4 fixture plus the
shipped target document still agree.
"""

from __future__ import annotations

import argparse
import contextlib
import io
import copy
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import worldgen_analyzer as wa  # noqa: E402
from test_worldgen_comparator import make_summary, make_window  # noqa: E402

FIXTURES = Path(__file__).resolve().parent / "fixtures"


def make_targets(**overrides: object) -> dict:
    doc = {
        "schema_version": wa.TARGETS_SCHEMA_VERSION,
        "source": "docs/worldgen-v4-baseline.md#4",
        "targets": [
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
        ],
        "documented_changes": [],
    }
    doc.update(overrides)
    return doc


class WorldgenTargetTests(unittest.TestCase):
    def test_pass_when_every_entry_is_inside_its_range(self) -> None:
        summary = make_summary(11)
        rc, report, failures = wa.evaluate_targets(summary, make_targets())
        self.assertEqual(rc, 0, failures)
        self.assertEqual(failures, [])
        self.assertIn("Required targets", report)
        self.assertIn("2/2 required targets pass", report)

    def test_below_above_and_missing_ranges_all_fail(self) -> None:
        summary = make_summary(11)
        summary["aggregates"]["macro_fixed"]["land_pct_median"] = 10.0
        summary["aggregates"]["macro_held_out"]["land_pct_median"] = 99.0
        doc = make_targets()
        doc["targets"].append(
            {
                "id": "absent_metric",
                "label": "Absent metric",
                "metric": "not_measured_anywhere",
                "buckets": ["macro_fixed"],
                "min": 0.0,
                "max": 1.0,
            }
        )
        rc, report, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 1)
        self.assertTrue(any("BELOW" in f for f in failures), failures)
        self.assertTrue(any("ABOVE" in f for f in failures), failures)
        self.assertTrue(any("MISSING" in f for f in failures), failures)
        self.assertIn("Misread or drifted entries", report)

    def test_documented_changes_are_separate_and_still_gated(self) -> None:
        summary = make_summary(11)
        doc = make_targets(
            documented_changes=[
                {
                    "id": "land_share_superseded",
                    "label": "Land share (superseded)",
                    "metric": "land_pct_median",
                    "buckets": ["macro_fixed"],
                    "min": 70.0,
                    "max": 80.0,
                    "reason": "coherent basins replaced uniform ocean share",
                }
            ]
        )
        rc, report, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 0, failures)
        self.assertIn("Documented intentional changes", report)
        self.assertIn("coherent basins replaced uniform ocean share", report)
        self.assertIn("1/1 documented changes stay inside", report)

        drifted = make_targets(
            documented_changes=[
                {
                    "id": "land_share_superseded",
                    "label": "Land share (superseded)",
                    "metric": "land_pct_median",
                    "buckets": ["macro_fixed"],
                    "min": 1.0,
                    "max": 2.0,
                    "reason": "stale band",
                }
            ]
        )
        rc, _, failures = wa.evaluate_targets(summary, drifted)
        self.assertEqual(rc, 1)
        self.assertTrue(any("documented change 'land_share_superseded'" in f for f in failures), failures)

    def test_biome_coverage_uses_the_window_median(self) -> None:
        w_a = make_window("macro_s1337_origin", "fixed", "macro", 1337, (0, 0), 64, 11)
        w_b = make_window("macro_s42_origin", "fixed", "macro", 42, (0, 0), 64, 11)
        w_a["biomes"]["Desert"] = {"id": 9, "samples": 100, "coverage_pct": 2.0}
        w_b["biomes"]["Desert"] = {"id": 9, "samples": 300, "coverage_pct": 6.0}
        windows = {w_a["protocol_id"]: w_a, w_b["protocol_id"]: w_b}
        summary = {
            "schema_version": 2,
            "quantile_method": "nearest_rank",
            "generator_version": 11,
            "fixed_seeds": [1337, 42],
            "held_out_seeds": [],
            "aggregates": {"macro_fixed": wa.aggregate_group([w_a, w_b])},
            "windows": windows,
            "perf": {},
        }
        doc = make_targets(
            targets=[
                {
                    "id": "desert_share",
                    "label": "Desert share",
                    "kind": "biome_coverage",
                    "biome": "Desert",
                    "buckets": ["macro_fixed"],
                    "min": 3.0,
                    "max": 8.0,
                    "unit": "%",
                }
            ]
        )
        rc, report, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 0, failures)
        self.assertIn("4", report)  # median of 2.0 and 6.0

        w_b["biomes"].pop("Desert")
        rc, _, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 1, "a single-window median must still be evaluated")
        self.assertTrue(any("BELOW" in f for f in failures), failures)
        w_a["biomes"].pop("Desert")
        rc, _, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 1)
        self.assertTrue(any("MISSING" in f for f in failures), failures)

    def test_window_median_respects_the_regime_filter(self) -> None:
        land = make_window("regional_s42_origin", "fixed", "regional", 42, (0, 0), 8, 11)
        sea = make_window("regional_s1337_origin", "fixed", "regional", 1337, (0, 0), 8, 11)
        land["fragmentation"]["effective_biome_count"] = 9.0
        sea["fragmentation"]["effective_biome_count"] = 1.5
        land["hydrology"]["rasterized_water"]["land_pct"] = 100.0
        sea["hydrology"]["rasterized_water"]["land_pct"] = 12.0
        windows = {w["protocol_id"]: w for w in (land, sea)}
        summary = {
            "schema_version": 2,
            "quantile_method": "nearest_rank",
            "generator_version": 11,
            "fixed_seeds": [1337, 42],
            "held_out_seeds": [],
            "aggregates": {"regional_fixed": wa.aggregate_group([land, sea])},
            "windows": windows,
            "perf": {},
        }
        doc = make_targets(
            targets=[
                {
                    "id": "biome_count",
                    "label": "Effective biome count",
                    "kind": "window_median",
                    "metric": "fragmentation.effective_biome_count",
                    "where": {"metric": "hydrology.rasterized_water.land_pct", "min": 50.0},
                    "buckets": ["regional_fixed"],
                    "min": 5.0,
                    "max": 10.0,
                }
            ]
        )
        rc, report, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 0, failures)
        self.assertIn("(1 win", report)

        # The whole-window aggregate median is the other (invalid) reading: 5.25
        # would hide that the ocean window carries 1.5 biomes.
        unfiltered = make_targets(
            targets=[
                {
                    "id": "biome_all",
                    "label": "Effective biome count (all windows)",
                    "metric": "effective_biome_count_median",
                    "buckets": ["regional_fixed"],
                    "min": 5.0,
                    "max": 10.0,
                }
            ]
        )
        rc, _, failures = wa.evaluate_targets(summary, unfiltered)
        self.assertEqual(rc, 0, failures)
        sea["fragmentation"]["effective_biome_count"] = 0.5
        summary["aggregates"]["regional_fixed"] = wa.aggregate_group([land, sea])
        rc, _, failures = wa.evaluate_targets(summary, unfiltered)
        self.assertEqual(rc, 1)

        # An unknown path inside a selected window fails closed.
        broken = copy.deepcopy(doc)
        broken["targets"][0]["metric"] = "fragmentation.not_a_field"
        with self.assertRaises(wa.TargetError):
            wa.evaluate_targets(summary, broken)

    def test_malformed_inputs_fail_closed(self) -> None:
        summary = make_summary(11)
        cases = {
            "schema": {"schema_version": 99, "targets": []},
            "no_targets": {"schema_version": wa.TARGETS_SCHEMA_VERSION, "targets": []},
            "kind": make_targets(targets=[{"id": "x", "buckets": ["macro_fixed"], "min": 0.0, "kind": "bogus"}]),
            "buckets": make_targets(targets=[{"id": "x", "metric": "land_pct_median", "buckets": [], "min": 0.0}]),
            "bounds": make_targets(
                targets=[{"id": "x", "metric": "land_pct_median", "buckets": ["macro_fixed"], "min": 5.0, "max": 1.0}]
            ),
            "no_bounds": make_targets(targets=[{"id": "x", "metric": "land_pct_median", "buckets": ["macro_fixed"]}]),
            "unknown_bucket": make_targets(
                targets=[{"id": "x", "metric": "land_pct_median", "buckets": ["macro_guess"], "min": 0.0}]
            ),
        }
        for name, doc in cases.items():
            with self.subTest(case=name):
                with self.assertRaises(wa.TargetError):
                    wa.evaluate_targets(summary, doc)

    def test_non_numeric_and_non_finite_values_are_rejected(self) -> None:
        summary = make_summary(11)
        summary["aggregates"]["macro_fixed"]["land_pct_median"] = "75"
        with self.assertRaises(wa.TargetError):
            wa.evaluate_targets(summary, make_targets())
        summary["aggregates"]["macro_fixed"]["land_pct_median"] = float("nan")
        with self.assertRaises(wa.TargetError):
            wa.evaluate_targets(summary, make_targets())

    def test_cli_exit_codes(self) -> None:
        summary = make_summary(11)
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            summary_path = tmp_path / "summary.json"
            targets_path = tmp_path / "targets.json"
            out_path = tmp_path / "report.md"
            summary_path.write_text(json.dumps(summary), encoding="utf-8")
            targets_path.write_text(json.dumps(make_targets()), encoding="utf-8")

            rc = wa.targets_cli(
                argparse.Namespace(summary=str(summary_path), targets=str(targets_path), out=str(out_path))
            )
            self.assertEqual(rc, 0)
            self.assertTrue(out_path.exists())
            self.assertIn("target-range gate", out_path.read_text(encoding="utf-8"))

            summary["aggregates"]["macro_fixed"]["land_pct_median"] = 1.0
            summary_path.write_text(json.dumps(summary), encoding="utf-8")
            quiet = io.StringIO()
            with contextlib.redirect_stdout(quiet), contextlib.redirect_stderr(quiet):
                rc = wa.targets_cli(argparse.Namespace(summary=str(summary_path), targets=str(targets_path), out=""))
            self.assertEqual(rc, 1)
            self.assertIn("BELOW", quiet.getvalue())
            rc = wa.targets_cli(
                argparse.Namespace(summary=str(tmp_path / "missing.json"), targets=str(targets_path), out="")
            )
            self.assertEqual(rc, 2)

    def test_shipped_target_document_is_well_formed(self) -> None:
        doc = json.loads((FIXTURES / "worldgen-v4-targets.json").read_text(encoding="utf-8"))
        self.assertEqual(doc["schema_version"], wa.TARGETS_SCHEMA_VERSION)
        entries = doc["targets"] + doc["documented_changes"]
        self.assertTrue(entries, "the shipped target document must define entries")
        ids = [e["id"] for e in entries]
        self.assertEqual(len(ids), len(set(ids)), "target ids must be unique")
        for entry in entries:
            with self.subTest(entry=entry["id"]):
                self.assertIn(entry.get("kind", "aggregate"), wa.VALID_TARGET_KINDS)
                self.assertIsInstance(entry["buckets"], list)
                self.assertTrue(entry["buckets"])
                self.assertTrue(entry.get("label"), "every entry needs a human-readable label")
                self.assertTrue(
                    "min" in entry or "max" in entry, "every entry needs at least one bound"
                )
        for entry in doc["documented_changes"]:
            with self.subTest(documented=entry["id"]):
                self.assertTrue(entry.get("reason"), "documented changes need a reason")

    def test_committed_v4_fixture_satisfies_the_shipped_targets(self) -> None:
        doc = json.loads((FIXTURES / "worldgen-v4-targets.json").read_text(encoding="utf-8"))
        summary = json.loads((FIXTURES / "worldgen-v4-baseline.json").read_text(encoding="utf-8"))
        rc, report, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 0, "\n".join(failures))
        self.assertIn("required targets pass", report)

    def test_committed_v4_fixture_is_structurally_valid(self) -> None:
        summary = json.loads((FIXTURES / "worldgen-v4-baseline.json").read_text(encoding="utf-8"))
        errs, completeness = wa._validate_summary(summary, "fixture")
        self.assertEqual(errs, [], "\n".join(errs))
        self.assertEqual(completeness, [], "\n".join(completeness))
        self.assertEqual(summary["generator_version"], wa.FINAL_V4_GENERATOR_VERSION)

    def test_v3_fixture_does_not_satisfy_the_v4_targets(self) -> None:
        """The baseline must not silently pass the v4 agreement."""
        doc = json.loads((FIXTURES / "worldgen-v4-targets.json").read_text(encoding="utf-8"))
        summary = json.loads((FIXTURES / "worldgen-v3-baseline.json").read_text(encoding="utf-8"))
        rc, _, failures = wa.evaluate_targets(summary, doc)
        self.assertEqual(rc, 1)
        self.assertTrue(failures)


if __name__ == "__main__":
    unittest.main(verbosity=2)
