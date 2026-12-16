#!/usr/bin/env python3
"""Tests for the WG-J6 benchmark report audit (issue #348, PR #373).

`tests/worldgen_benchmark_summary.py` turns the twelve raw reports under
`docs/benchmarks/worldgen-v4-wg-j6/` into the tables quoted by
`docs/worldgen-v4-final.md`. The report must never be transcribed by hand, so the
tool has to fail loudly instead of inventing a number:

* a metric a report does not print is an error, never a silent zero;
* an unregistered, missing or duplicated pass is an error;
* contract verdicts apply to the Phase A protocol passes only, the extended,
  initial-load and 1024 passes stay `NOT_APPLICABLE` and are compared to the
  reference thresholds separately;
* the arena unit matches the Phase A document (decimal MB, not MiB);
* LOD activity is reported from the reports themselves, including the 118 041
  jobs the short passes never show;
* the output is deterministic.
"""

from __future__ import annotations

import contextlib
import io
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import worldgen_benchmark_summary as bs  # noqa: E402

REPORTS = Path(__file__).resolve().parent.parent / "docs" / "benchmarks" / "worldgen-v4-wg-j6"


def load() -> list[bs.PassReport]:
    return bs.load_reports(REPORTS)


class RegistryTests(unittest.TestCase):
    def test_every_registered_report_exists(self) -> None:
        reports = load()
        self.assertEqual([r.pass_id for r in reports], list(range(1, 13)))

    def test_registry_ids_are_unique(self) -> None:
        ids = [spec[0] for spec in bs.REGISTRY.values()]
        self.assertEqual(sorted(ids), list(range(1, 13)))

    def test_unregistered_report_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            for stem in bs.REGISTRY:
                shutil.copyfile(REPORTS / f"{stem}.txt", directory / f"{stem}.txt")
            shutil.copyfile(REPORTS / "pass1_seed42_first_process.txt", directory / "pass13_stray.txt")
            with self.assertRaises(bs.ReportError):
                bs.load_reports(directory)

    def test_missing_report_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            for stem in bs.REGISTRY:
                if stem != "pass5_seed1337_control":
                    shutil.copyfile(REPORTS / f"{stem}.txt", directory / f"{stem}.txt")
            with self.assertRaises(bs.ReportError):
                bs.load_reports(directory)

    def test_duplicated_pass_id_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            for stem in bs.REGISTRY:
                shutil.copyfile(REPORTS / f"{stem}.txt", directory / f"{stem}.txt")
            saved = dict(bs.REGISTRY)
            try:
                bs.REGISTRY["pass2_seed42_warm"] = (1, 42, 15, 2, bs.CONTRACT)
                with self.assertRaises(bs.ReportError):
                    bs.load_reports(directory)
            finally:
                bs.REGISTRY.clear()
                bs.REGISTRY.update(saved)


class ParseTests(unittest.TestCase):
    def test_values_match_the_raw_report(self) -> None:
        report = load()[0]
        self.assertAlmostEqual(report["gpu_avg"], 1.499, places=3)
        self.assertAlmostEqual(report["frame_p95"], 3.734, places=3)
        self.assertAlmostEqual(report["terrain_gen"], 1.952, places=3)
        self.assertEqual(int(report["opaque_vertices"]), 72_020_072)
        self.assertEqual(int(report["staging_failures"]), 0)
        self.assertEqual(int(report["pool_rejected"]), 0)

    def test_missing_metric_is_an_error(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            source = REPORTS / "pass1_seed42_first_process.txt"
            lines = source.read_text(encoding="utf-8").splitlines()
            kept = [line for line in lines if not line.startswith("  arena.highWaterBytes")]
            self.assertLess(len(kept), len(lines))
            target = directory / source.name
            target.write_text("\n".join(kept), encoding="utf-8")
            with self.assertRaises(bs.ReportError):
                bs.parse_report(target)

    def test_unregistered_stem_is_an_error(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "pass99_unknown.txt"
            target.write_text("Frames: 1\n", encoding="utf-8")
            with self.assertRaises(bs.ReportError):
                bs.parse_report(target)

    def test_missing_metric_accessor_raises(self) -> None:
        report = load()[0]
        with self.assertRaises(bs.ReportError):
            _ = report["does_not_exist"]

    def test_arena_is_decimal_megabytes(self) -> None:
        reports = {r.pass_id: r for r in load()}
        self.assertAlmostEqual(reports[1]["arena_peak_mb"], 318.0, delta=1.0)
        self.assertAlmostEqual(reports[7]["arena_peak_mb"], 754.3, delta=0.5)
        self.assertAlmostEqual(reports[10]["arena_peak_mb"], 1818.3, delta=1.0)
        # 1 818 MB decimal would be ~1734 MiB, so a MiB reading is detected here.
        self.assertGreater(reports[10]["arena_peak_mb"], 1800.0)


class BudgetTests(unittest.TestCase):
    def setUp(self) -> None:
        self.reports = {r.pass_id: r for r in load()}

    def test_protocol_passes_pass_the_gpu_budget(self) -> None:
        for pass_id in (1, 2, 3, 5, 6):
            self.assertEqual(bs.contract_verdict(self.reports[pass_id], "gpu_avg"), bs.PASS)
            self.assertEqual(bs.contract_verdict(self.reports[pass_id], "gpu_p95"), bs.PASS)
            self.assertEqual(bs.contract_verdict(self.reports[pass_id], "frame_p99"), bs.PASS)

    def test_soft_cap_is_distinct_from_hard_cap(self) -> None:
        self.assertEqual(bs.contract_verdict(self.reports[1], "arena_peak_mb"), bs.SOFT)
        synthetic = bs.PassReport("synthetic", 99, 42, 15, 2, bs.CONTRACT,
                                  {"arena_peak_mb": 401.0, "gpu_avg": 1.86})
        self.assertEqual(bs.contract_verdict(synthetic, "arena_peak_mb"), bs.HARD)
        self.assertEqual(bs.contract_verdict(synthetic, "gpu_avg"), bs.HARD)

    def test_soft_boundary_is_inclusive(self) -> None:
        synthetic = bs.PassReport("synthetic", 99, 42, 15, 2, bs.CONTRACT, {"gpu_avg": 1.50})
        self.assertEqual(bs.contract_verdict(synthetic, "gpu_avg"), bs.PASS)

    def test_non_protocol_scenarios_are_not_applicable(self) -> None:
        for pass_id in (4, 7, 8, 9, 10, 11, 12):
            self.assertEqual(
                bs.contract_verdict(self.reports[pass_id], "gpu_avg"), bs.NOT_APPLICABLE)
            self.assertEqual(
                bs.contract_verdict(self.reports[pass_id], "arena_peak_mb"), bs.NOT_APPLICABLE)

    def test_missing_metric_is_not_measured(self) -> None:
        synthetic = bs.PassReport("synthetic", 99, 42, 15, 2, bs.CONTRACT, {})
        self.assertEqual(bs.contract_verdict(synthetic, "gpu_avg"), bs.NOT_MEASURED)

    def test_unknown_budget_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError):
            bs.contract_verdict(self.reports[1], "not_a_budget")

    def test_reference_gap_names_the_threshold(self) -> None:
        self.assertIn("hard 400", bs.reference_gap(self.reports[7], "arena_peak_mb"))
        self.assertIn("soft 300", bs.reference_gap(self.reports[11], "arena_peak_mb"))
        self.assertIn("soft", bs.reference_gap(self.reports[12], "arena_peak_mb"))

    def test_gap_list_covers_every_non_protocol_overrun(self) -> None:
        gaps = bs.table_reference_gaps(load())
        for expected in ("P7 gpu_avg", "P8 gpu_avg", "P10 gpu_avg", "P4 arena_peak_mb",
                         "P7 arena_peak_mb", "P10 frame_p95", "P11 arena_peak_mb"):
            self.assertIn(expected, gaps)
        self.assertNotIn("P1 gpu_avg", gaps)
        self.assertNotIn("P5 arena_peak_mb", gaps)


class LodTests(unittest.TestCase):
    def test_lod_jobs_only_in_extended_passes(self) -> None:
        reports = load()
        with_lod = [r.pass_id for r in reports if r.lod_jobs]
        self.assertEqual(with_lod, [7, 8, 10, 11, 12])
        for report in reports:
            if report.pass_id not in with_lod:
                self.assertEqual(report.lod_jobs, 0)

    def test_lod_totals_match_the_reports(self) -> None:
        summary = bs.summarize(load())
        lod = summary["lod"]
        self.assertEqual(lod["jobs"], 118_041)
        self.assertAlmostEqual(lod["worker_total_ms"], 1932.391, places=3)
        self.assertEqual(lod["passes_with_lod"], [7, 8, 10, 11, 12])
        self.assertEqual(lod["contract_passes_without_lod"], [1, 2, 3, 4, 5, 6, 9])

    def test_per_pass_lod_cost(self) -> None:
        reports = {r.pass_id: r for r in load()}
        self.assertEqual(reports[7].lod_jobs, 16_707)
        self.assertAlmostEqual(reports[7].lod_avg_ms, 0.0190447, places=7)
        self.assertEqual(reports[12].lod_jobs, 40_883)
        self.assertAlmostEqual(reports[12].lod_total_ms, 579.611, places=3)


class GeometryTests(unittest.TestCase):
    def test_cumulative_vertices_come_from_the_reports(self) -> None:
        reports = {r.pass_id: r for r in load()}
        self.assertEqual(int(reports[1]["opaque_vertices"]), 72_020_072)
        self.assertEqual(int(reports[3]["opaque_vertices"]), 73_405_396)
        self.assertEqual(int(reports[7]["opaque_vertices"]), 122_854_348)
        self.assertEqual(int(reports[11]["opaque_vertices"]), 29_120_844)
        self.assertEqual(int(reports[12]["opaque_vertices"]), 30_542_068)

    def test_geometry_table_normalises_by_measured_seconds(self) -> None:
        table = bs.table_geometry(load())
        self.assertIn("opaque vertices / measured second", table)
        self.assertEqual(table.count("\n"), 13)  # header + separator + 12 rows


class CliTests(unittest.TestCase):
    def _run(self, argv: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = bs.main(argv)
        return code, out.getvalue(), err.getvalue()

    def test_check_succeeds(self) -> None:
        code, out, _ = self._run(["--check"])
        self.assertEqual(code, 0)
        self.assertIn("12 passes", out)
        self.assertIn("118041 LOD jobs", out)

    def test_error_exit_code_is_two(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            code, _, err = self._run(["--dir", tmp, "--check"])
        self.assertEqual(code, 2)
        self.assertIn("missing raw report", err)

    def test_tables_are_deterministic(self) -> None:
        for name in sorted(bs.TABLES):
            self.assertEqual(bs.TABLES[name][1](load()), bs.TABLES[name][1](load()))

    def test_every_table_starts_with_a_header(self) -> None:
        for name, (_, builder) in bs.TABLES.items():
            text = builder(load())
            if name == "gaps":
                self.assertTrue(text.startswith("- "), "gaps must stay a bullet list")
                continue
            self.assertTrue(text.startswith("| "), f"{name} has no Markdown header")


if __name__ == "__main__":
    unittest.main(verbosity=2)
