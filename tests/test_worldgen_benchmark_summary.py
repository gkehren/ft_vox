#!/usr/bin/env python3
"""Tests for the WG-J6 benchmark report audit (issue #348, PR #373).

`tests/worldgen_benchmark_summary.py` turns the twelve raw reports under
`docs/benchmarks/worldgen-v4-wg-j6/` into the tables published in
`docs/worldgen-v4-benchmarks.md` (the generated tables of `docs/worldgen-v4-final.md`
§7). The report must never be transcribed by hand, so the tool has to fail loudly
instead of inventing a number:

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
import dataclasses
import io
import re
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


class IdentityTests(unittest.TestCase):
    """The registry must not be trusted over the report's own metadata."""

    def _parse_as(self, source: str, stem: str, mutate=None) -> bs.PassReport:
        with tempfile.TemporaryDirectory() as tmp:
            text = (REPORTS / f"{source}.txt").read_text(encoding="utf-8")
            if mutate:
                text = mutate(text)
            target = Path(tmp) / f"{stem}.txt"
            target.write_text(text, encoding="utf-8")
            return bs.parse_report(target)

    def test_metadata_matches_the_registry(self) -> None:
        reports = {r.pass_id: r for r in load()}
        self.assertEqual(reports[1].revision, "658f948f3b70")
        self.assertAlmostEqual(reports[1].measured_s, 15.0021, places=4)
        self.assertAlmostEqual(reports[12].measured_s, 60.0, places=4)
        self.assertIsNone(reports[1].view_switch_blocks)
        self.assertEqual(reports[4].view_switch_blocks, 1024)
        self.assertEqual(reports[10].view_switch_blocks, 1024)

    def test_scenario_is_derived_from_content(self) -> None:
        self.assertEqual(bs.derive_scenario(15, 2, None), bs.CONTRACT)
        self.assertEqual(bs.derive_scenario(15, 0, None), bs.INITIAL_LOAD)
        self.assertEqual(bs.derive_scenario(60, 30, None), bs.EXTENDED)
        self.assertEqual(bs.derive_scenario(15, 2, 1024), bs.SWITCH_1024)

    def test_settled_report_under_a_contract_name_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError):
            self._parse_as("pass7_seed42_settled_512", "pass1_seed42_first_process")

    def test_contract_report_under_a_settled_name_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError):
            self._parse_as("pass1_seed42_first_process", "pass7_seed42_settled_512")

    def test_wrong_seed_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError):
            self._parse_as("pass1_seed42_first_process", "pass1_seed42_first_process",
                           lambda t: t.replace("Seed: 42  Duration", "Seed: 43  Duration"))

    def test_wrong_duration_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError):
            self._parse_as("pass1_seed42_first_process", "pass1_seed42_first_process",
                           lambda t: t.replace("Duration: 15s", "Duration: 60s"))

    def test_missing_view_switch_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError):
            self._parse_as("pass4_seed42_view_switch_1024", "pass4_seed42_view_switch_1024",
                           lambda t: chr(10).join(l for l in t.splitlines()
                                                 if "View switch" not in l))

    def test_unexpected_view_switch_is_rejected(self) -> None:
        def add_switch(text: str) -> str:
            lines = text.splitlines()
            out = []
            for line in lines:
                out.append(line)
                if line.startswith("Viewport: "):
                    out.append("  View switch -> 1024 blocks at 25% of measurement")
            return chr(10).join(out)

        with self.assertRaises(bs.ReportError):
            self._parse_as("pass2_seed42_warm", "pass2_seed42_warm", add_switch)

    def test_wrong_viewport_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError):
            self._parse_as("pass1_seed42_first_process", "pass1_seed42_first_process",
                           lambda t: t.replace("Viewport: 1920x1080", "Viewport: 1280x720"))

    def test_wrong_present_mode_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError):
            self._parse_as("pass1_seed42_first_process", "pass1_seed42_first_process",
                           lambda t: t.replace("PresentMode: IMMEDIATE", "PresentMode: FIFO"))

    def test_unknown_revision_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError):
            self._parse_as("pass1_seed42_first_process", "pass1_seed42_first_process",
                           lambda t: t.replace("Revision: 658f948f3b70", "Revision: 0000000"))

    def test_gpu_without_samples_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError):
            self._parse_as("pass1_seed42_first_process", "pass1_seed42_first_process",
                           lambda t: t.replace("samples=8150 avgMs=", "samples=0 avgMs="))

    def test_terrain_jobs_without_population_is_rejected(self) -> None:
        # Only the count changes: the line keeps the raw report's syntax, so the
        # rejection has to come from the population check, not from a parse miss.
        def zero_population(text: str) -> str:
            return re.sub(r"TerrainGen  n=\d+", "TerrainGen  n=0", text)

        with self.assertRaises(bs.ReportError) as context:
            self._parse_as("pass1_seed42_first_process", "pass1_seed42_first_process",
                           zero_population)
        self.assertIn("TerrainGen/n=0", str(context.exception))
        self.assertIn("without a population", str(context.exception))

    def test_mesh_jobs_without_population_is_rejected(self) -> None:
        def zero_population(text: str) -> str:
            return re.sub(r"MeshBuild   n=\d+", "MeshBuild   n=0", text)

        with self.assertRaises(bs.ReportError) as context:
            self._parse_as("pass1_seed42_first_process", "pass1_seed42_first_process",
                           zero_population)
        self.assertIn("MeshBuild/n=0", str(context.exception))
        self.assertIn("without a population", str(context.exception))

    def test_report_without_frames_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError):
            self._parse_as("pass1_seed42_first_process", "pass1_seed42_first_process",
                           lambda t: t.replace("Measured: 15.0021s  Frames: 8152", "Measured: 15.0021s  Frames: 0"))

    def test_measured_duration_drives_the_normalisation(self) -> None:
        report = load()[0]
        table = bs.table_geometry([report])
        expected = f"{int(report['opaque_vertices'] / report.measured_s):,}".replace(",", ",")
        self.assertIn(expected, table)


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
        for expected in ("P7 `gpu_avg`", "P8 `gpu_avg`", "P10 `gpu_avg`",
                         "P4 `arena_peak_mb`", "P7 `arena_peak_mb`", "P10 `frame_p95`",
                         "P11 `arena_peak_mb`"):
            self.assertIn(expected, gaps)
        self.assertNotIn("P1 `gpu_avg`", gaps)
        self.assertNotIn("P5 `arena_peak_mb`", gaps)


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
        # Only the contract passes are meant: 4 is a 1024 switch, 9 initial load.
        self.assertEqual(lod["contract_passes_without_lod"], [1, 2, 3, 5, 6])
        self.assertEqual(lod["passes_without_lod"], [1, 2, 3, 4, 5, 6, 9])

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


class DocumentTests(unittest.TestCase):
    """The published tables must be the generated ones, not a transcription."""

    def setUp(self) -> None:
        self.reports = load()
        self.doc = bs.DOC_PATH
        self.assertTrue(self.doc.exists(), "the published report must exist")

    def _copy(self, tmp: str, mutate=None) -> Path:
        target = Path(tmp) / "report.md"
        text = self.doc.read_text(encoding="utf-8")
        target.write_text(mutate(text) if mutate else text, encoding="utf-8")
        return target

    def test_published_report_matches_the_reports(self) -> None:
        self.assertEqual(bs.verify_document(self.reports, self.doc), [])

    def test_every_block_is_marked(self) -> None:
        text = self.doc.read_text(encoding="utf-8")
        for name in bs.ALL_TABLES:
            self.assertIn(bs.BLOCK_BEGIN.format(name=name), text)
            self.assertIn(bs.BLOCK_END.format(name=name), text)

    def test_perturbed_table_is_detected(self) -> None:
        def corrupt(text: str) -> str:
            begin = bs.BLOCK_BEGIN.format(name="passes")
            start = text.index(begin) + len(begin)
            stop = text.index(bs.BLOCK_END.format(name="passes"))
            return text[:start] + chr(10) + "| 1 | 42 | wrong | 9.999 / 9.999 |" + text[stop:]

        with tempfile.TemporaryDirectory() as tmp:
            problems = bs.verify_document(self.reports, self._copy(tmp, corrupt))
        self.assertTrue(problems)
        self.assertIn("passes", problems[0])

    def test_missing_marker_is_reported(self) -> None:
        def drop(text: str) -> str:
            return text.replace(bs.BLOCK_END.format(name="lod"), "")

        with tempfile.TemporaryDirectory() as tmp:
            problems = bs.verify_document(self.reports, self._copy(tmp, drop))
        self.assertTrue(any("lod" in p for p in problems))

    def test_inverted_markers_are_rejected(self) -> None:
        def invert(text: str) -> str:
            begin = bs.BLOCK_BEGIN.format(name="lod")
            end = bs.BLOCK_END.format(name="lod")
            return text.replace(begin, "@KEEP@").replace(end, begin).replace("@KEEP@", end)

        with tempfile.TemporaryDirectory() as tmp:
            target = self._copy(tmp, invert)
            with self.assertRaises(bs.ReportError):
                bs.update_document(self.reports, target)
            self.assertEqual(bs.verify_document(self.reports, target)[0][:9], "document:")

    def test_duplicated_marker_is_rejected_without_writing(self) -> None:
        def duplicate(text: str) -> str:
            begin = bs.BLOCK_BEGIN.format(name="gaps")
            return text.replace(begin, begin + chr(10) + begin)

        with tempfile.TemporaryDirectory() as tmp:
            target = self._copy(tmp, duplicate)
            before = target.read_text(encoding="utf-8")
            with self.assertRaises(bs.ReportError):
                bs.update_document(self.reports, target)
            self.assertEqual(target.read_text(encoding="utf-8"), before)

    def test_update_document_restores_a_perturbed_block(self) -> None:
        def corrupt(text: str) -> str:
            begin = bs.BLOCK_BEGIN.format(name="geometry")
            start = text.index(begin) + len(begin)
            stop = text.index(bs.BLOCK_END.format(name="geometry"))
            return text[:start] + chr(10) + "stale table" + text[stop:]

        with tempfile.TemporaryDirectory() as tmp:
            target = self._copy(tmp, corrupt)
            updated = bs.update_document(self.reports, target)
            self.assertIn("geometry", updated)
            self.assertEqual(bs.verify_document(self.reports, target), [])

    def test_update_document_preserves_crlf_line_endings(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "report.md"
            text = self.doc.read_text(encoding="utf-8").replace("\n", "\r\n")
            target.write_bytes(text.encode("utf-8"))
            bs.update_document(self.reports, target)
            raw = target.read_bytes()
            self.assertGreater(raw.count(b"\r\n"), 0)
            self.assertEqual(raw.count(b"\r\n"), raw.count(b"\n"))
            self.assertEqual(bs.verify_document(self.reports, target), [])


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
        self.assertIn("3 CPU seeds", out)

    def test_error_exit_code_is_two(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            code, _, err = self._run(["--dir", tmp, "--check"])
        self.assertEqual(code, 2)
        self.assertIn("missing raw report", err)

    def test_tables_are_deterministic(self) -> None:
        for name in sorted(bs.TABLES):
            self.assertEqual(bs.TABLES[name][1](load()), bs.TABLES[name][1](load()))
        cpu = bs.load_cpu_reports()
        for name in sorted(bs.CPU_TABLES):
            self.assertEqual(bs.CPU_TABLES[name][1](cpu), bs.CPU_TABLES[name][1](cpu))

    def test_every_table_starts_with_a_header(self) -> None:
        for name, (_, builder) in bs.TABLES.items():
            text = builder(load())
            if name == "gaps":
                self.assertTrue(text.startswith("- "), "gaps must stay a bullet list")
                continue
            self.assertTrue(text.startswith("| "), f"{name} has no Markdown header")
        for name, (_, builder) in bs.CPU_TABLES.items():
            self.assertTrue(builder(bs.load_cpu_reports()).startswith("| "),
                            f"{name} has no Markdown header")


class CpuTests(unittest.TestCase):
    """The CPU section of the report is generated too, from the three JSON reports."""

    def setUp(self) -> None:
        self.cpu = bs.load_cpu_reports()

    def _spec(self, key: str) -> bs.CpuCase:
        return next(spec for spec in bs.CPU_CASES if spec.key == key)

    def test_reports_are_the_three_seeds(self) -> None:
        self.assertEqual(sorted(self.cpu), sorted(bs.CPU_SEEDS))
        self.assertEqual(bs.CPU_SEEDS, (1337, 42, 863251))

    def test_median_is_the_middle_seed(self) -> None:
        spec = self._spec("tiled_cold_p95")
        values = sorted(self.cpu[seed].statistic(spec) for seed in bs.CPU_SEEDS)
        self.assertAlmostEqual(bs.cpu_median(self.cpu, spec), values[1], places=6)
        self.assertEqual(bs.cpu_value_label(bs.cpu_median(self.cpu, spec), spec.unit), "1,053.5")

    def test_dispersed_p95_and_p99_caps_are_not_swapped(self) -> None:
        # Phase A: p95 is 2.50 soft / 3.10 hard, p99 is 3.00 soft / 3.75 hard.
        p95 = self._spec("dispersed_cold_p95")
        p99 = self._spec("dispersed_cold_p99")
        self.assertEqual((p95.soft, p95.hard), (2.50, 3.10))
        self.assertEqual((p99.soft, p99.hard), (3.00, 3.75))
        self.assertGreaterEqual(p99.soft, p95.soft)
        self.assertGreater(p99.hard, p95.hard)
        # Swap guard: 3.05 ms is soft under the real p95 caps. With the two
        # pairs exchanged (p95 hard = 3.00) the same value would read as hard.
        self.assertEqual(bs.classify(3.05, p95.soft, p95.hard), bs.SOFT)
        self.assertEqual(bs.classify(3.05, p95.soft, 3.00), bs.HARD)
        self.assertEqual(bs.classify(3.15, p95.soft, p95.hard), bs.HARD)
        self.assertEqual(bs.classify(3.15, p99.soft, p99.hard), bs.SOFT)

    def test_both_dispersed_regimes_are_published(self) -> None:
        labels = [spec.label for spec in bs.CPU_CASES]
        self.assertTrue(any("pass 1, empty cache" in label for label in labels))
        self.assertTrue(any("pass 2, reused cache" in label for label in labels))
        table = bs.table_cpu(self.cpu)
        self.assertIn("pass 2, reused cache", table)
        # the reused-cache rows carry the same caps but are not contract rows
        self.assertEqual(self._spec("dispersed_warm_p95").scope, bs.CPU_REFERENCE)
        self.assertEqual(self._spec("dispersed_cold_p95").scope, bs.CPU_CONTRACT)

    def test_every_exceedance_is_above_a_cap(self) -> None:
        found = bs.cpu_exceedances(self.cpu)
        self.assertTrue(found)
        for spec, seed, value in found:
            self.assertIn(seed, bs.CPU_SEEDS)
            limit = spec.hard if (spec.hard is not None and value > spec.hard) else spec.soft
            self.assertIsNotNone(limit)
            self.assertGreater(value, limit)
            self.assertEqual(bs.classify(value, spec.soft, spec.hard),
                             bs.HARD if value > spec.hard else bs.SOFT)

    def test_seed_42_warm_dispersed_hard_crossing_is_documented(self) -> None:
        spec = self._spec("dispersed_warm_p95")
        value = self.cpu[42].statistic(spec)
        self.assertGreater(value, 3.10)
        self.assertEqual(bs.classify(value, spec.soft, spec.hard), bs.HARD)
        # the median stays inside the soft cap: a per-seed flag, not a contract verdict
        self.assertEqual(bs.classify(bs.cpu_median(self.cpu, spec), spec.soft, spec.hard), bs.PASS)
        table = bs.table_cpu_exceedances(self.cpu)
        self.assertIn("Dispersed p95 (pass 2, reused cache) | 42 | 3.13", table)
        self.assertIn("`HARD_CAP_EXCEEDED`", table)

    def test_table_reports_the_median_verdict_per_row(self) -> None:
        table = bs.table_cpu(self.cpu)
        self.assertIn("| `SOFT_CAP_EXCEEDED` | contract |", table)
        self.assertIn("| `PASS` | contract |", table)
        # the informational RSS row has no budget and is never a PASS
        self.assertIn("| — (informational) | `NOT_APPLICABLE` | reference |", table)

    def test_memory_rows_come_from_the_report(self) -> None:
        spec = self._spec("worker_cache")
        self.assertEqual(spec.source, "memory:worldgen_cache_total_per_worker")
        self.assertEqual(self.cpu[42].statistic(spec), 78604 / 1024)
        dense = self._spec("dense_scratch")
        self.assertAlmostEqual(self.cpu[1337].statistic(dense), 10650240 / 1048576, places=6)


class CpuReportRejectionTests(unittest.TestCase):
    """A CPU report that is not the campaign must never reach a verdict."""

    def _directory(self, tmp: str, mutate=None, *, name: str = "perf_seed_42.json") -> Path:
        directory = Path(tmp)
        for seed in bs.CPU_SEEDS:
            source = bs.CPU_DIR / f"perf_seed_{seed}.json"
            (directory / source.name).write_bytes(source.read_bytes())
        if mutate is not None:
            target = directory / name
            data = __import__("json").loads(target.read_text(encoding="utf-8"))
            mutate(data)
            target.write_text(__import__("json").dumps(data), encoding="utf-8")
        return directory

    def test_campaign_loads(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            reports = bs.load_cpu_reports(self._directory(tmp))
            table = bs.table_cpu(reports)
        self.assertEqual(sorted(reports), sorted(bs.CPU_SEEDS))
        self.assertIn("Chunk micro cold p50", table)

    def test_zero_population_is_rejected(self) -> None:
        def zero(data: dict) -> None:
            data["cases"]["micro_chunk_cold"]["stats"]["count"] = 0

        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(bs.ReportError) as context:
                # the population is checked when a row is read for a verdict
                bs.table_cpu(bs.load_cpu_reports(self._directory(tmp, zero)))
        message = str(context.exception)
        self.assertIn("holds 0 sample(s)", message)
        self.assertIn("the protocol fixes 100", message)
        self.assertIn("perf_seed_42.json", message)

    def test_wrong_generator_version_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(bs.ReportError) as context:
                bs.load_cpu_reports(self._directory(tmp, lambda d: d.update(generator_version=10)))
        self.assertIn("generator", str(context.exception))

    def test_wrong_quantile_method_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(bs.ReportError) as context:
                bs.load_cpu_reports(self._directory(tmp, lambda d: d.update(quantile_method="linear")))
        self.assertIn("quantile", str(context.exception))

    def test_renamed_report_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(bs.ReportError) as context:
                bs.load_cpu_reports(self._directory(tmp, lambda d: d.update(seed=1337)))
        self.assertIn("seed", str(context.exception))

    def test_unregistered_extra_report_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            directory = self._directory(tmp)
            (directory / "perf_seed_7.json").write_bytes(
                (bs.CPU_DIR / "perf_seed_42.json").read_bytes())
            with self.assertRaises(bs.ReportError) as context:
                bs.load_cpu_reports(directory)
        self.assertIn("unregistered", str(context.exception))



class CpuWorkloadTests(unittest.TestCase):
    """A report measured with another workload is not the campaign."""

    def _load(self, mutate, name: str = "perf_seed_42.json") -> dict[int, bs.CpuReport]:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            for seed in bs.CPU_SEEDS:
                source = bs.CPU_DIR / f"perf_seed_{seed}.json"
                (directory / source.name).write_bytes(source.read_bytes())
            target = directory / name
            data = __import__("json").loads(target.read_text(encoding="utf-8"))
            mutate(data)
            target.write_text(__import__("json").dumps(data), encoding="utf-8")
            return bs.load_cpu_reports(directory)

    def _statistic(self, mutate, spec_key: str = "tiled_cold_p95") -> float:
        reports = self._load(mutate)
        spec = next(s for s in bs.CPU_CASES if s.key == spec_key)
        return reports[42].statistic(spec)

    def test_campaign_config_is_the_phase_a_workload(self) -> None:
        self.assertEqual(bs.CPU_CONFIG["chunk_grid"], 16)
        self.assertEqual(bs.CPU_CONFIG["dispersed_stride"], 31)
        self.assertEqual(bs.CPU_CONFIG["micro_chunk_samples"], 100)
        self.assertEqual(bs.CPU_CONFIG["point_samples"], 500)
        self.assertEqual(bs.CPU_CONFIG["map_iterations"], 20)
        self.assertEqual(bs.CPU_CONFIG["map_size"], 256)
        for seed, report in bs.load_cpu_reports().items():
            self.assertEqual(report.config, bs.CPU_CONFIG, seed)

    def test_wrong_workload_is_rejected(self) -> None:
        for key, value in (("chunk_grid", 8), ("map_iterations", 5), ("dispersed_stride", 30),
                           ("map_size", 128), ("point_samples", 100),
                           ("micro_chunk_samples", 50)):
            with self.subTest(key=key):
                with self.assertRaises(bs.ReportError) as ctx:
                    self._load(lambda d, k=key, v=value: d["config"].__setitem__(k, v))
                self.assertIn(key, str(ctx.exception))

    def test_unknown_config_key_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError) as ctx:
            self._load(lambda d: d["config"].__setitem__("extra_sweep", 4))
        self.assertIn("unknown config key", str(ctx.exception))

    def test_missing_config_key_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError) as ctx:
            self._load(lambda d: d["config"].pop("map_size"))
        self.assertIn("map_size", str(ctx.exception))


class CpuPopulationTests(unittest.TestCase):
    """A verdict may only rest on the population the protocol fixes."""

    def _load(self, mutate) -> dict[int, bs.CpuReport]:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            for seed in bs.CPU_SEEDS:
                source = bs.CPU_DIR / f"perf_seed_{seed}.json"
                (directory / source.name).write_bytes(source.read_bytes())
            target = directory / "perf_seed_42.json"
            data = __import__("json").loads(target.read_text(encoding="utf-8"))
            mutate(data["cases"])
            target.write_text(__import__("json").dumps(data), encoding="utf-8")
            return bs.load_cpu_reports(directory)

    def _spec(self, key: str) -> bs.CpuCase:
        return next(s for s in bs.CPU_CASES if s.key == key)

    def test_short_population_is_rejected(self) -> None:
        for case, expected in (("micro_chunk_cold", 100), ("stream_chunk_dispersed_pass1_empty_cache", 256),
                               ("map_biome_256_zoom0.10_tiled_cold", 20)):
            with self.subTest(case=case):
                with self.assertRaises(bs.ReportError) as ctx:
                    bs.table_cpu(self._load(
                        lambda cases, c=case: cases[c]["stats"].__setitem__(
                            "count", cases[c]["stats"]["count"] - 1)))
                self.assertIn(str(expected), str(ctx.exception))

    def test_p99_from_a_small_population_is_rejected(self) -> None:
        spec = dataclasses.replace(self._spec("tiled_cold_p95"), stat="p99")
        with self.assertRaises(bs.ReportError):
            self._load(lambda cases: None)[42].statistic(spec)

    def test_missing_representativeness_flag_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError) as ctx:
            bs.table_cpu(self._load(
                lambda cases: cases["map_biome_256_zoom0.10_tiled_cold"].pop(
                    "p95_representative")))
        self.assertIn("p95_representative", str(ctx.exception))

    def test_unrepresentative_percentile_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError) as ctx:
            bs.table_cpu(self._load(
                lambda cases: cases["map_biome_256_zoom0.10_tiled_cold"].__setitem__(
                    "p95_representative", False)))
        self.assertIn("not representative", str(ctx.exception))

    def test_failed_calls_are_rejected(self) -> None:
        with self.assertRaises(bs.ReportError) as ctx:
            bs.table_cpu(self._load(
                lambda cases: cases["map_biome_256_zoom0.10_tiled_cold"].__setitem__(
                    "failed_calls", 1)))
        self.assertIn("failed_calls", str(ctx.exception))

    def test_non_finite_and_negative_values_are_rejected(self) -> None:
        for value in (float("nan"), float("inf"), -1.0, 0.0):
            with self.subTest(value=value):
                with self.assertRaises(bs.ReportError):
                    bs.table_cpu(self._load(
                        lambda cases, v=value: cases[
                            "map_biome_256_zoom0.10_tiled_cold"]["stats"].__setitem__(
                                "p95", v)))

    def test_region_counters_come_from_region_stats(self) -> None:
        fallback = self._spec("fallback_pixels")
        dense = self._spec("dense_tiles")
        scaffold = self._load(lambda cases: None)
        self.assertEqual(scaffold[42].statistic(fallback), 0.0)
        self.assertGreater(scaffold[42].statistic(dense), 0.0)
        self.assertEqual(bs.classify(scaffold[42].statistic(fallback), fallback.soft, fallback.hard),
                         bs.PASS)

    def test_a_fallback_pixel_fails_the_row(self) -> None:
        def leak(cases: dict) -> None:
            cases["map_biome_256_zoom0.10_tiled_cold"]["region_stats"]["fallback_pixels_total"] = 3

        spec = self._spec("fallback_pixels")
        value = self._load(leak)[42].statistic(spec)
        self.assertEqual(value, 3.0)
        self.assertEqual(bs.classify(value, spec.soft, spec.hard), bs.HARD)

    def test_empty_region_population_is_rejected(self) -> None:
        def empty(cases: dict) -> None:
            for case in cases.values():
                if "region_stats" in case:
                    case["region_stats"]["dense_tiles_total"] = 0

        with self.assertRaises(bs.ReportError) as ctx:
            self._load(empty)[42].statistic(self._spec("dense_tiles"))
        self.assertIn("no dense tile", str(ctx.exception))


class CliErrorTests(unittest.TestCase):
    """Every mode reports a bad report the same way: `ERROR:`, exit 2, no traceback."""

    def _run(self, argv: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = bs.main(argv)
        return code, out.getvalue(), err.getvalue()

    def _broken_cpu_dir(self, tmp: str) -> Path:
        directory = Path(tmp)
        for seed in bs.CPU_SEEDS:
            source = bs.CPU_DIR / f"perf_seed_{seed}.json"
            (directory / source.name).write_bytes(source.read_bytes())
        target = directory / "perf_seed_42.json"
        data = __import__("json").loads(target.read_text(encoding="utf-8"))
        data["cases"]["micro_chunk_cold"]["stats"].pop("p50")
        target.write_text(__import__("json").dumps(data), encoding="utf-8")
        return directory

    def test_every_mode_reports_a_bad_cpu_report_the_same_way(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            cpu_dir = str(self._broken_cpu_dir(tmp))
            for mode in (["--check"], ["--json"], ["--table", "cpu"]):
                with self.subTest(mode=mode):
                    code, out, err = self._run(["--cpu-dir", cpu_dir, *mode])
                    self.assertEqual(code, 2)
                    self.assertTrue(err.startswith("ERROR: "), err)
                    self.assertNotIn("Traceback", err + out)
                    self.assertNotIn("STALE", err)

    def test_update_doc_writes_nothing_when_a_report_is_bad(self) -> None:
        source = bs.DOC_PATH.read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory() as tmp:
            cpu_dir = str(self._broken_cpu_dir(tmp))
            target = Path(tmp) / "report.md"
            target.write_text(source, encoding="utf-8")
            before = target.read_text(encoding="utf-8")
            code, _, err = self._run(["--cpu-dir", cpu_dir, "--update-doc", "--doc", str(target)])
            self.assertEqual(code, 2)
            self.assertIn("nothing was written", err)
            self.assertEqual(target.read_text(encoding="utf-8"), before)

    def test_missing_directory_is_reported_not_raised(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            code, _, err = self._run(["--dir", tmp, "--json"])
        self.assertEqual(code, 2)
        self.assertIn("ERROR: missing raw report", err)


class FallbackAggregationTests(unittest.TestCase):
    """A failure counter must never be judged on the median of three seeds."""

    def _spec(self, key: str) -> bs.CpuCase:
        return next(s for s in bs.CPU_CASES if s.key == key)

    def _with_one_seed(self, seed: int, value: int) -> dict[int, bs.CpuReport]:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            for other in bs.CPU_SEEDS:
                source = bs.CPU_DIR / f"perf_seed_{other}.json"
                (directory / source.name).write_bytes(source.read_bytes())
            target = directory / f"perf_seed_{seed}.json"
            data = __import__("json").loads(target.read_text(encoding="utf-8"))
            data["cases"]["map_biome_256_zoom0.10_tiled_cold"]["region_stats"][
                "fallback_pixels_total"] = value
            target.write_text(__import__("json").dumps(data), encoding="utf-8")
            return bs.load_cpu_reports(directory)

    def test_zero_on_every_seed_passes(self) -> None:
        spec = self._spec("fallback_pixels")
        cpu = bs.load_cpu_reports()
        self.assertEqual(spec.aggregate, "sum")
        self.assertEqual(bs.cpu_aggregate(cpu, spec), 0.0)
        self.assertEqual(bs.classify(0.0, spec.soft, spec.hard), bs.PASS)

    def test_one_seed_with_a_fallback_pixel_fails_the_row(self) -> None:
        spec = self._spec("fallback_pixels")
        cpu = self._with_one_seed(42, 2)
        self.assertEqual([cpu[s].statistic(spec) for s in bs.CPU_SEEDS][1], 2.0)
        # the median of (0, 2, 0) is 0: that is exactly why the row must sum
        self.assertEqual(bs.cpu_median(cpu, spec), 0.0)
        self.assertEqual(bs.cpu_aggregate(cpu, spec), 2.0)
        self.assertEqual(bs.classify(bs.cpu_aggregate(cpu, spec), spec.soft, spec.hard), bs.HARD)
        row = next(line for line in bs.table_cpu(cpu).splitlines() if "fallback" in line)
        self.assertIn("2 (sum)", row)
        self.assertIn("`HARD_CAP_EXCEEDED`", row)

    def test_latency_verdicts_are_unchanged_by_the_aggregation(self) -> None:
        cpu = bs.load_cpu_reports()
        for key, verdict in (("tiled_cold_p95", bs.SOFT), ("tiled_warm_p95", bs.SOFT),
                             ("chunk_cold", bs.PASS), ("dispersed_warm_p95", bs.PASS)):
            with self.subTest(key=key):
                spec = self._spec(key)
                self.assertEqual(spec.aggregate, "median")
                self.assertEqual(bs.classify(bs.cpu_aggregate(cpu, spec), spec.soft, spec.hard),
                                 verdict)


class ParserShapeTests(unittest.TestCase):
    """Malformed shapes are a ReportError, never a traceback or a silent zero."""

    def _load(self, mutate_cases=None, mutate_document=None) -> dict[int, bs.CpuReport]:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            for seed in bs.CPU_SEEDS:
                source = bs.CPU_DIR / f"perf_seed_{seed}.json"
                (directory / source.name).write_bytes(source.read_bytes())
            target = directory / "perf_seed_42.json"
            data = __import__("json").loads(target.read_text(encoding="utf-8"))
            if mutate_document is not None:
                mutate_document(data)
            if mutate_cases is not None:
                mutate_cases(data["cases"])
            target.write_text(__import__("json").dumps(data), encoding="utf-8")
            return bs.load_cpu_reports(directory)

    def _spec(self, key: str = "chunk_cold") -> bs.CpuCase:
        return next(s for s in bs.CPU_CASES if s.key == key)

    def test_non_integer_population_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError) as ctx:
            bs.table_cpu(self._load(lambda cases: cases["micro_chunk_cold"]["stats"].__setitem__(
                "count", 20.5)))
        self.assertIn("integer sample count", str(ctx.exception))

    def test_negative_population_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError) as ctx:
            bs.table_cpu(self._load(lambda cases: cases["micro_chunk_cold"]["stats"].__setitem__(
                "count", -3)))
        self.assertIn("negative sample count", str(ctx.exception))

    def test_case_that_is_not_an_object_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError) as ctx:
            bs.table_cpu(self._load(lambda cases: cases.__setitem__("micro_chunk_cold", "nope")))
        self.assertIn("not an object", str(ctx.exception))

    def test_case_without_stats_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError) as ctx:
            bs.table_cpu(self._load(lambda cases: cases["micro_chunk_cold"].pop("stats")))
        self.assertIn("stats", str(ctx.exception))

    def test_negative_region_counter_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError) as ctx:
            bs.table_cpu(self._load(lambda cases: cases["map_biome_256_zoom0.10_tiled_cold"][
                "region_stats"].__setitem__("fallback_pixels_total", -1)))
        self.assertIn("negative", str(ctx.exception))

    def test_non_integer_region_counter_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError) as ctx:
            bs.table_cpu(self._load(lambda cases: cases["map_biome_256_zoom0.10_tiled_cold"][
                "region_stats"].__setitem__("dense_tiles_total", 8000.5)))
        self.assertIn("integer counter", str(ctx.exception))

    def test_cases_field_that_is_not_an_object_is_rejected(self) -> None:
        with self.assertRaises(bs.ReportError) as ctx:
            self._load(mutate_document=lambda data: data.__setitem__("cases", []))
        self.assertIn("no cases", str(ctx.exception))


class CpuRepeatTests(unittest.TestCase):
    """Issue #379 repeat reports on `a087248` get the same validation as the primary run."""

    def _copy_repeats(self, tmp: str) -> Path:
        directory = Path(tmp)
        for seed in bs.CPU_SEEDS:
            source = bs.CPU_DIR / f"perf_seed_{seed}.json"
            (directory / source.name).write_bytes(source.read_bytes())
        for filename, _, _ in bs.CPU_REPEAT_REGISTRY:
            source = bs.CPU_DIR / filename
            (directory / source.name).write_bytes(source.read_bytes())
        return directory

    def test_repeat_campaign_loads_and_hard_crossings_do_not_reproduce(self) -> None:
        cpu = bs.load_cpu_reports()
        repeats = bs.load_cpu_repeat_reports()
        self.assertEqual(len(repeats), len(bs.CPU_REPEAT_REGISTRY))
        by_label = dict(repeats)
        spec_by_key = {spec.key: spec for spec in bs.CPU_CASES}
        for label in ("42 r1", "42 r2", "42 r3"):
            self.assertEqual(
                bs.classify(by_label[label].statistic(spec_by_key["dispersed_warm_p95"]), 2.50, 3.10),
                bs.PASS,
            )
            self.assertEqual(
                bs.classify(by_label[label].statistic(spec_by_key["tiled_warm_p95"]), 950.0, 1250.0),
                bs.PASS,
            )
            self.assertEqual(by_label[label].statistic(spec_by_key["fallback_pixels"]), 0.0)
        table = bs.table_cpu_repeats(cpu, repeats)
        for label, _ in repeats:
            self.assertIn(label, table)
        self.assertIn("Dispersed p95 (pass 2, reused cache) | 2.50 / 3.10 ms | reference | 3.13 `HARD` | 2.31 | 2.37 | 2.23 |", table)

    def test_missing_repeat_report_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            directory = self._copy_repeats(tmp)
            (directory / "perf_seed_42_repeat2.json").unlink()
            with self.assertRaises(bs.ReportError) as ctx:
                bs.load_cpu_repeat_reports(directory)
            self.assertIn("missing CPU repeat report", str(ctx.exception))

    def test_unregistered_repeat_report_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            directory = self._copy_repeats(tmp)
            (directory / "perf_seed_42_repeat9.json").write_bytes(
                (bs.CPU_DIR / "perf_seed_42_repeat1.json").read_bytes()
            )
            with self.assertRaises(bs.ReportError) as ctx:
                bs.load_cpu_repeat_reports(directory)
            self.assertIn("unregistered CPU repeat report", str(ctx.exception))

    def test_wrong_seed_repeat_report_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            directory = self._copy_repeats(tmp)
            target = directory / "perf_seed_42_repeat1.json"
            data = __import__("json").loads(target.read_text(encoding="utf-8"))
            data["seed"] = 1337
            target.write_text(__import__("json").dumps(data), encoding="utf-8")
            with self.assertRaises(bs.ReportError) as ctx:
                bs.load_cpu_repeat_reports(directory)
            self.assertIn("expected 42", str(ctx.exception))


if __name__ == "__main__":
    unittest.main(verbosity=2)
