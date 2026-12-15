#!/usr/bin/env python3
"""Automated unit tests for the strict Worldgen A/B comparator (P2-01, P2-02, P3-01, P3-02, issue #339)."""

from __future__ import annotations

import copy
import json
import math
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import worldgen_analyzer as wa


def make_window(
    wid: str,
    group: str = "fixed",
    preset: str = "regional",
    seed: int = 1337,
    center: tuple[int, int] = (0, 0),
    step: int = 8,
    gen_v: int = 3,
    voxel_enabled: bool = False,
) -> dict:
    return {
        "schema_version": 2,
        "quantile_method": "nearest_rank",
        "generator_version": gen_v,
        "protocol_id": wid,
        "protocol_group": group,
        "window": {
            "preset": preset,
            "seed": seed,
            "center_x": center[0],
            "center_z": center[1],
            "width": 64,
            "height": 64,
            "step_blocks": step,
            "world_min_x": center[0] - 32 * step,
            "world_max_x": center[0] + 31 * step,
            "world_min_z": center[1] - 32 * step,
            "world_max_z": center[1] + 31 * step,
        },
        "fragmentation": {
            "terrestrial_components_per_km2": 100.0,
            "terrestrial_interior_components_per_km2": 82.5,
            "terrestrial_interior_area_blocks2": {"p50": 128.0, "p90": 1024.0},
            "terrestrial_single_sample_fraction": 0.25,
            "terrestrial_boundary_transition_rate": 0.15,
            "effective_biome_count": 8.0,
        },
        "biomes": {
            "Ocean": {"id": 4, "samples": 1024, "coverage_pct": 25.0},
            "Plains": {"id": 6, "samples": 2048, "coverage_pct": 50.0},
            "Forest": {"id": 7, "samples": 984, "coverage_pct": 24.0234},
            "Ice Spikes": {"id": 3, "samples": 20, "coverage_pct": 0.4883},
            "Oasis": {"id": 28, "samples": 20, "coverage_pct": 0.4883},
        },
        "relief": {
            "height_land": {"count": 3072, "p50": 80.0, "p95": 120.0, "p99": 140.0, "max": 180.0},
            "land_above_160_pct": 1.0,
            "local_relief_amplitude": {"p95": 70.0},
            "peaks_above_30_per_km2": 2.0,
            "slope_max_delta": {"p95": 2.0},
        },
        "hydrology": {
            "drainage_graph_exact": {
                "active_nodes": 20,
                "inland_terminal_lakes": 2,
                "confluences": 3,
                "flow_histogram_all": [0, 5, 4, 3, 2, 2, 4],
                "flow_histogram_active": [0, 5, 4, 3, 2, 2, 4],
                "active_flow_saturation": {
                    "flow_cap_value": 6,
                    "saturated_active_nodes": 4,
                    "active_nodes": 20,
                    "defined": True,
                    "saturation_pct": 20.0,
                },
                "chain_length_blocks": {"p50": 160.0, "p90": 320.0, "max": 480.0},
                "chain_reaching_ocean_pct": 50.0,
            },
            "rasterized_water": {
                "land_pct": 75.0,
                "ocean_pct": 25.0,
                "river_pct": 3.0,
                "elevated_water_pct": 2.0,
                "raster_link_connectivity_status": "measured" if step == 1 else "no_eligible_links",
                "raster_links_tested": 10 if step == 1 else 0,
                "raster_links_connected": 10 if step == 1 else 0,
                "raster_link_connectivity_pct": 100.0 if step == 1 else None,
            },
        },
        "voxel_audit_exact": (
            {
                "enabled": True,
                "chunk_grid": 4,
                "chunk_stride": 1,
                "vegetation": {
                    "canopy_column_pct": 25.0,
                    "logs_per_chunk": 40.0,
                    "foliage_per_chunk": 250.0,
                    "small_veg_per_chunk": 20.0,
                },
                "underground": {"cave_air_pct": 14.0},
                "surface_vs_post_erosion_height_delta": {"mean_abs": 0.9},
            }
            if voxel_enabled
            else {"enabled": False}
        ),
    }


def make_perf(seed: int = 1337, gen_v: int = 3) -> dict:
    province_bytes = 264 if gen_v >= 4 else 0
    geology_bytes = 516 if gen_v >= 8 else 0
    return {
        "schema_version": 2,
        "quantile_method": "nearest_rank",
        "generator_version": gen_v,
        "seed": seed,
        "ok": True,
        "config": {
            "chunk_grid": 16,
            "dispersed_stride": 31,
            "micro_chunk_samples": 100,
            "point_samples": 500,
            "map_iterations": 20,
            "map_size": 256,
        },
        "memory_bytes": {
            "drainage_cache_per_worker": 53248,
            **(
                {
                    "province_cache_per_worker": province_bytes,
                    "worldgen_cache_total_per_worker": 53248 + province_bytes + geology_bytes,
                }
                if gen_v >= 4
                else {}
            ),
            **({"geology_cache_per_worker": geology_bytes} if gen_v >= 8 else {}),
            "biome_region_dense_scratch_cap": 10650240,
            "biome_region_tiled_scratch_cap": 696960,
            "chunk_target_buffers": 87040,
            "process_peak_rss": 16000000,
        },
        "cases": {
            "micro_chunk_cold": {
                "category": "micro_cache",
                "unit": "ms/chunk",
                "p95_representative": True,
                "p99_representative": True,
                "failed_calls": 0,
                "stats": {"count": 100, "p50": 1.5, "p95": 1.9, "p99": 2.1, "max": 2.4},
            },
            "micro_point_getBiomeAt_cold": {
                "category": "micro_cache",
                "unit": "us/sample",
                "p95_representative": True,
                "p99_representative": True,
                "failed_calls": 0,
                "stats": {"count": 500, "p50": 0.8, "p95": 1.2, "p99": 1.4, "max": 1.8},
            },
            "stream_chunk_adjacent_pass1_empty_cache": {
                "category": "streaming",
                "unit": "ms/chunk",
                "p95_representative": True,
                "p99_representative": True,
                "failed_calls": 0,
                "stats": {"count": 256, "p50": 1.4, "p95": 1.8, "p99": 2.0, "max": 2.3},
            },
            "map_biome_256_zoom1.0_dense_cold": {
                "category": "map_region",
                "unit": "ms/map",
                "p95_representative": True,
                "p99_representative": False,
                "failed_calls": 0,
                "stats": {"count": 20, "p50": 10.0, "p95": 11.0, "p99": 11.5, "max": 11.5},
                "region_stats": {
                    "dense_tiles_total": 20,
                    "fallback_pixels_total": 0,
                    "peak_scratch_bytes": 2704000,
                },
            },
        },
    }


def make_summary(gen_v: int = 3) -> dict:
    w_mfix = make_window("macro_s1337_origin", "fixed", "macro", 1337, (0, 0), 64, gen_v, True)
    w_mho = make_window("macro_s202607_origin", "held_out", "macro", 202607, (0, 0), 64, gen_v, False)
    w_fix = make_window("regional_s1337_origin", "fixed", "regional", 1337, (0, 0), 8, gen_v, True)
    w_extra = make_window("regional_s42_southeast", "fixed_extra", "regional", 42, (2560, -2560), 8, gen_v, False)
    w_loc = make_window("local_s1337_river_steps", "fixed", "local", 1337, (464, -224), 1, gen_v, False)
    wins = {
        w_mfix["protocol_id"]: w_mfix,
        w_mho["protocol_id"]: w_mho,
        w_fix["protocol_id"]: w_fix,
        w_extra["protocol_id"]: w_extra,
        w_loc["protocol_id"]: w_loc,
    }
    return {
        "schema_version": 2,
        "quantile_method": "nearest_rank",
        "generator_version": gen_v,
        "fixed_seeds": [1337, 42],
        "held_out_seeds": [202607],
        "aggregates": {
            "macro_fixed": wa.aggregate_group([w_mfix]),
            "macro_held_out": wa.aggregate_group([w_mho]),
            "regional_fixed": wa.aggregate_group([w_fix]),
            "regional_fixed_extra": wa.aggregate_group([w_extra]),
            "local_fixed": wa.aggregate_group([w_loc]),
        },
        "windows": wins,
        "perf": {"1337": make_perf(1337, gen_v)},
    }


class WorldgenComparatorTests(unittest.TestCase):
    def test_hydrology_mixed_schema(self) -> None:
        base = make_summary(3)
        candidate = copy.deepcopy(base)
        window = next(iter(candidate["windows"].values()))
        window["schema_version"] = 3
        graph = window["hydrology"]["drainage_graph_exact"]
        graph.update(active_links=18, links_by_order=[10, 4, 3, 1], active_chains=10,
                     chains_to_connected_lake_ge_2000=3, open_tarns=1, discharge_cap=24, discharge_saturation_pct=20,
                     chain_terminating_inland_pct=50.0,
                     discharge_histogram=[0]*23+[16, 4], flow_histogram_active=[0]*23+[16, 4])
        graph["active_flow_saturation"]["flow_cap_value"] = 24
        for key in wa.WATER_DISTRIBUTIONS:
            cnt = 18 if key == "nominal_width_blocks" else 2
            graph[key] = dict(count=cnt, p50=1, p90=2, p99=2, max=2)
        rc, report, msgs = wa.compare_summaries(base, candidate, allow_partial=False)
        self.assertEqual(rc, 0, msgs)
        self.assertIn("water_discharge_at_24_pct", report)
        self.assertIn("caps 6", report)
        self.assertIn("`discharge_at_24_pct` | N/A | 20.000", report)
        self.assertIn("`connected_lake_ge_2000_pct` | N/A | 30.000", report)
        for key, value in (("discharge_saturation_pct", 99), ("discharge_histogram", [1]), ("lake_area", {}), ("links_by_order", None)):
            saved = graph.pop(key)
            self.assertNotEqual(wa.compare_summaries(base, candidate, allow_partial=False)[0], 0)
            graph[key] = value
            self.assertNotEqual(wa.compare_summaries(base, candidate, allow_partial=False)[0], 0)
            graph[key] = saved

    def test_self_comparison_passes_and_includes_all_sections(self) -> None:
        base = make_summary(3)
        rc, report, msgs = wa.compare_summaries(base, copy.deepcopy(base), allow_partial=False)
        self.assertEqual(rc, 0, f"expected pass, got {msgs}")
        self.assertEqual(msgs, [])
        self.assertNotIn("PARTIAL COMPARISON", report)
        self.assertIn("regional_s42_southeast", report)
        self.assertIn("terrestrial_interior_components_per_km2_median", report)
        self.assertIn("terrestrial_interior_area_p90_median", report)
        self.assertIn("ocean_pct_median", report)
        self.assertIn("height_land_p99_median", report)
        self.assertIn("height_land_max_median", report)
        self.assertIn("chain_len_max_median", report)
        self.assertIn("inland_terminal_lakes_mean", report)
        self.assertIn("confluences_mean", report)
        self.assertIn("raster_links_tested_total", report)
        self.assertIn("Individual Biome Coverage Distribution", report)
        self.assertIn("Fixed (macro_fixed)", report)
        self.assertIn("Held-Out (macro_held_out)", report)
        self.assertIn("Base p99", report)
        self.assertIn("Cand Max", report)
        self.assertIn("Map / Region Generation Statistics", report)
        self.assertIn("peak_scratch_bytes", report)
        self.assertIn("Memory Accounting Deltas", report)
        self.assertIn("theoretical_cap", report)
        self.assertIn("retained_cap", report)
        self.assertIn("observed_peak_scratch", report)
        self.assertIn("process_peak_rss", report)
        self.assertIn("voxel.canopy_column_pct_median", report)

    def test_committed_v3_fixture_self_comparison_clean(self) -> None:
        fixture = Path(__file__).resolve().parent / "fixtures" / "worldgen-v3-baseline.json"
        doc = json.loads(fixture.read_text(encoding="utf-8"))
        rc, report, msgs = wa.compare_summaries(doc, copy.deepcopy(doc), allow_partial=False)
        self.assertEqual(rc, 0, f"fixture self-compare failed: {msgs}")
        self.assertEqual(msgs, [])
        self.assertIn("(32 windows)", report)

    def test_cross_generator_version_allowed(self) -> None:
        base = make_summary(3)
        cand = make_summary(4)
        rc, report, msgs = wa.compare_summaries(base, cand, allow_partial=False)
        self.assertEqual(rc, 0, f"v3->v4 should be allowed, got {msgs}")
        self.assertIn("(v3 -> v4,", report)

    def test_internal_generator_version_mismatch_rejected(self) -> None:
        base = make_summary(3)
        cand = make_summary(4)
        cand["windows"]["regional_s1337_origin"]["generator_version"] = 3
        rc, _, msgs = wa.compare_summaries(base, cand, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("generator_version" in m for m in msgs))

    def test_unsupported_schema_rejected(self) -> None:
        base = make_summary(3)
        cand = make_summary(3)
        cand["schema_version"] = 1
        rc, _, msgs = wa.compare_summaries(base, cand, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("schema_version" in m for m in msgs))

    def test_protocol_group_and_id_and_preset_validation(self) -> None:
        # protocol_id mismatch with dictionary key.
        base = make_summary(3)
        cand = make_summary(3)
        cand["windows"]["regional_s1337_origin"]["protocol_id"] = "wrong_id"
        rc, _, msgs = wa.compare_summaries(base, cand, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("protocol_id" in m for m in msgs))

        # protocol_group modification detected (even when seed is valid for new group).
        cand2 = make_summary(3)
        cand2["windows"]["regional_s1337_origin"]["protocol_group"] = "fixed_extra"
        cand2["aggregates"] = {
            b: wa.aggregate_group(ws)
            for b, ws in wa._group_windows_by_bucket(cand2["windows"]).items()
        }
        rc2, _, msgs2 = wa.compare_summaries(base, cand2, allow_partial=True)
        self.assertNotEqual(rc2, 0)
        self.assertTrue(any("protocol_group mismatch" in m for m in msgs2))

        # Held-out seed reclassified into fixed group rejected.
        cand3 = make_summary(3)
        cand3["windows"]["macro_s202607_origin"]["protocol_group"] = "fixed"
        rc3, _, msgs3 = wa.compare_summaries(base, cand3, allow_partial=True)
        self.assertNotEqual(rc3, 0)
        self.assertTrue(any("held-out seed" in m for m in msgs3))

        # Preset mismatch rejected.
        cand4 = make_summary(3)
        cand4["windows"]["regional_s1337_origin"]["window"]["preset"] = "macro"
        cand4["aggregates"] = {
            b: wa.aggregate_group(ws)
            for b, ws in wa._group_windows_by_bucket(cand4["windows"]).items()
        }
        rc4, _, msgs4 = wa.compare_summaries(base, cand4, allow_partial=True)
        self.assertNotEqual(rc4, 0)
        self.assertTrue(any("mismatch on preset" in m for m in msgs4))

    def test_quantile_method_and_perf_integrity_validation(self) -> None:
        base = make_summary(3)

        # Incompatible quantile_method rejected.
        cand_q = make_summary(3)
        cand_q["quantile_method"] = "linear"
        rc, _, msgs = wa.compare_summaries(base, cand_q, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("quantile_method" in m for m in msgs))

        # perf.ok == False rejected even with --allow-partial.
        cand_ok = make_summary(3)
        cand_ok["perf"]["1337"]["ok"] = False
        rc, _, msgs = wa.compare_summaries(base, cand_ok, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("ok=False" in m for m in msgs))

        # failed_calls > 0 rejected even with --allow-partial.
        cand_fc = make_summary(3)
        cand_fc["perf"]["1337"]["cases"]["micro_chunk_cold"]["failed_calls"] = 1
        rc, _, msgs = wa.compare_summaries(base, cand_fc, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("failed_calls" in m for m in msgs))

        # stats.count inconsistent with config rejected.
        cand_cnt = make_summary(3)
        cand_cnt["perf"]["1337"]["cases"]["stream_chunk_adjacent_pass1_empty_cache"]["stats"]["count"] = 64
        rc, _, msgs = wa.compare_summaries(base, cand_cnt, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("stats.count" in m for m in msgs))

        # p95_representative inconsistent with count rejected.
        cand_rep = make_summary(3)
        cand_rep["perf"]["1337"]["cases"]["map_biome_256_zoom1.0_dense_cold"]["p95_representative"] = False
        rc, _, msgs = wa.compare_summaries(base, cand_rep, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("p95_representative" in m for m in msgs))

        # Perf seed key vs internal seed mismatch rejected.
        cand_sk = make_summary(3)
        cand_sk["perf"]["1337"]["seed"] = 42
        rc, _, msgs = wa.compare_summaries(base, cand_sk, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("does not match perf key" in m for m in msgs))

    def test_inconsistent_stored_aggregate_rejected(self) -> None:
        base = make_summary(3)
        cand = make_summary(3)
        cand["aggregates"]["regional_fixed"]["land_pct_median"] = 12.34
        rc, _, msgs = wa.compare_summaries(base, cand, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("disagrees with source windows" in m for m in msgs))

    def test_missing_required_fields_and_non_finite_values_rejected_cleanly(self) -> None:
        base = make_summary(3)

        # Missing required nested field -> explicit error, no KeyError.
        cand_miss = make_summary(3)
        del cand_miss["windows"]["regional_s1337_origin"]["relief"]["height_land"]["p95"]
        rc, _, msgs = wa.compare_summaries(base, cand_miss, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("relief.height_land.p95" in m for m in msgs))

        # Non-finite float (NaN / Inf) -> explicit error.
        for bad in (math.nan, math.inf, -math.inf):
            cand_nf = make_summary(3)
            cand_nf["windows"]["regional_s1337_origin"]["relief"]["height_land"]["p50"] = bad
            rc, _, msgs = wa.compare_summaries(base, cand_nf, allow_partial=True)
            self.assertNotEqual(rc, 0)
            self.assertTrue(any("finite" in m for m in msgs))

    def test_missing_window_fails_strict_and_warns_partial(self) -> None:
        base = make_summary(3)
        cand = make_summary(3)
        del cand["windows"]["regional_s42_southeast"]
        del cand["aggregates"]["regional_fixed_extra"]

        rc_strict, _, msgs_strict = wa.compare_summaries(base, cand, allow_partial=False)
        self.assertNotEqual(rc_strict, 0)
        self.assertTrue(any("missing window" in m for m in msgs_strict))

        rc_part, report_part, msgs_part = wa.compare_summaries(base, cand, allow_partial=True)
        self.assertEqual(rc_part, 0)
        self.assertIn("PARTIAL COMPARISON", report_part)
        self.assertTrue(any("regional_s42_southeast" in m for m in msgs_part))

    def test_multiple_partial_warnings_all_rendered_in_header(self) -> None:
        # P3-01: missing window + missing aggregate metric + missing perf case must ALL appear in header.
        base = make_summary(3)
        cand = make_summary(3)
        del cand["windows"]["regional_s42_southeast"]
        del cand["aggregates"]["regional_fixed_extra"]
        del cand["aggregates"]["regional_fixed"]["slope_p95_median"]
        del cand["perf"]["1337"]["cases"]["micro_chunk_cold"]

        rc, report, msgs = wa.compare_summaries(base, cand, allow_partial=True)
        self.assertEqual(rc, 0, f"expected partial pass, got {msgs}")
        self.assertGreaterEqual(len(msgs), 3)
        self.assertIn("PARTIAL COMPARISON", report)
        for m in msgs:
            self.assertIn(m, report, f"warning missing from markdown report: {m}")

    def test_window_parameter_mismatches_always_fail(self) -> None:
        for field, bad_val in [("seed", 9999), ("center_x", 16), ("step_blocks", 16)]:
            base = make_summary(3)
            cand = make_summary(3)
            cand["windows"]["regional_s1337_origin"]["window"][field] = bad_val
            rc, _, msgs = wa.compare_summaries(base, cand, allow_partial=True)
            self.assertNotEqual(rc, 0, f"mismatch on {field} must fail even with --allow-partial")
            self.assertTrue(any(field in m for m in msgs))

    def test_perf_incompatibilities_detected(self) -> None:
        # Missing perf case fails strict, allowed with --allow-partial.
        base = make_summary(3)
        cand = make_summary(3)
        del cand["perf"]["1337"]["cases"]["micro_chunk_cold"]
        rc_s, _, _ = wa.compare_summaries(base, cand, allow_partial=False)
        self.assertNotEqual(rc_s, 0)
        rc_p, rep_p, _ = wa.compare_summaries(base, cand, allow_partial=True)
        self.assertEqual(rc_p, 0)
        self.assertIn("PARTIAL COMPARISON", rep_p)

        # Unit mismatch always fails.
        cand2 = make_summary(3)
        cand2["perf"]["1337"]["cases"]["micro_chunk_cold"]["unit"] = "us/chunk"
        rc_u, _, msgs_u = wa.compare_summaries(base, cand2, allow_partial=True)
        self.assertNotEqual(rc_u, 0)
        self.assertTrue(any("unit mismatch" in m for m in msgs_u))

        # Perf config mismatch always fails (with internally consistent count).
        cand3 = make_summary(3)
        cand3["perf"]["1337"]["config"]["map_iterations"] = 5
        cand3["perf"]["1337"]["cases"]["map_biome_256_zoom1.0_dense_cold"]["stats"]["count"] = 5
        cand3["perf"]["1337"]["cases"]["map_biome_256_zoom1.0_dense_cold"]["p95_representative"] = False
        rc_c, _, msgs_c = wa.compare_summaries(base, cand3, allow_partial=True)
        self.assertNotEqual(rc_c, 0)
        self.assertTrue(any("config.map_iterations" in m for m in msgs_c))

    def test_p2_02_regressions_visible_in_report(self) -> None:
        base = make_summary(3)
        cand = make_summary(4)

        # Non-zero fallback_pixels_total + peak_scratch_bytes growth.
        cand["perf"]["1337"]["cases"]["map_biome_256_zoom1.0_dense_cold"]["region_stats"]["fallback_pixels_total"] = 12
        cand["perf"]["1337"]["cases"]["map_biome_256_zoom1.0_dense_cold"]["region_stats"]["peak_scratch_bytes"] = 3000000

        # Hydrology link coverage drop (10/10 -> 1/1 keeps 100%, but counts must show -9).
        cand["windows"]["local_s1337_river_steps"]["hydrology"]["rasterized_water"]["raster_links_tested"] = 1
        cand["windows"]["local_s1337_river_steps"]["hydrology"]["rasterized_water"]["raster_links_connected"] = 1

        # Biome distribution shift: redistribute Ice Spikes' 20 samples into Oasis (total stays 4096).
        cand["windows"]["macro_s1337_origin"]["biomes"]["Ice Spikes"]["samples"] = 0
        cand["windows"]["macro_s1337_origin"]["biomes"]["Ice Spikes"]["coverage_pct"] = 0.0
        cand["windows"]["macro_s1337_origin"]["biomes"]["Oasis"]["samples"] = 40
        cand["windows"]["macro_s1337_origin"]["biomes"]["Oasis"]["coverage_pct"] = round(100.0 * 40 / 4096, 4)

        # Recompute candidate aggregates so stored aggregates remain valid.
        cand["aggregates"] = {
            b: wa.aggregate_group(ws)
            for b, ws in wa._group_windows_by_bucket(cand["windows"]).items()
        }

        rc, report, msgs = wa.compare_summaries(base, cand, allow_partial=False)
        self.assertEqual(rc, 0, f"expected valid comparison, got {msgs}")
        self.assertIn("FALLBACK CONTRACT WARNING", report)
        self.assertIn("WARNING: non-zero fallback", report)
        self.assertIn("+296000", report)
        self.assertIn("10/10 -> 1/1", report)
        self.assertIn("| `local_fixed` | 1 | 1/1 | `raster_links_tested_total` | 10 | 1 | -9 |", report)
        self.assertIn("DISAPPEARED", report)
        self.assertIn("RARE_SHIFT", report)

    def test_p3_02_height_percentiles_not_mixed_and_zero_land_handled(self) -> None:
        base = make_summary(3)
        cand = make_summary(4)

        # Distinct distributions: Base 80 / 120, Cand 90 / 145 -> Δp50/Δp95 = +10 / +25.
        cand["windows"]["regional_s1337_origin"]["relief"]["height_land"]["p50"] = 90.0
        cand["windows"]["regional_s1337_origin"]["relief"]["height_land"]["p95"] = 145.0

        # Zero-land window: count == 0 must render N/A.
        base["windows"]["regional_s42_southeast"]["relief"]["height_land"]["count"] = 0
        cand["windows"]["regional_s42_southeast"]["relief"]["height_land"]["count"] = 0

        base["aggregates"] = {
            b: wa.aggregate_group(ws)
            for b, ws in wa._group_windows_by_bucket(base["windows"]).items()
        }
        cand["aggregates"] = {
            b: wa.aggregate_group(ws)
            for b, ws in wa._group_windows_by_bucket(cand["windows"]).items()
        }

        rc, report, msgs = wa.compare_summaries(base, cand, allow_partial=False)
        self.assertEqual(rc, 0, f"expected pass, got {msgs}")
        self.assertIn("| 80 / 120 | 90 / 145 | +10 / +25 |", report)
        self.assertIn("| `regional_s42_southeast` | `fixed_extra` | 75.0 (+0.0) | 100.0 (+0.0) | 15.0 (+0.0) | N/A | N/A | N/A |", report)

    def test_partial_mode_compares_equivalent_window_population_and_missing_region_stat_not_zero(self) -> None:
        base = make_summary(3)
        w2 = make_window("regional_s42_origin", "fixed", "regional", 42, (0, 0), 8, 3, False)
        w2["hydrology"]["rasterized_water"]["land_pct"] = 15.0
        base["windows"][w2["protocol_id"]] = w2
        base["aggregates"]["regional_fixed"] = wa.aggregate_group(
            [base["windows"]["regional_s1337_origin"], w2]
        )

        # Candidate lacks regional_s42_origin and drops fallback_pixels_total from region_stats.
        cand = make_summary(3)
        del cand["perf"]["1337"]["cases"]["map_biome_256_zoom1.0_dense_cold"]["region_stats"]["fallback_pixels_total"]

        rc, report, msgs = wa.compare_summaries(base, cand, allow_partial=True)
        self.assertEqual(rc, 0, f"expected partial pass, got {msgs}")
        # Both baseline and candidate regional_fixed must be recomputed on the 1 shared window (land_pct = 75.0 -> delta +0.000).
        self.assertIn("| `regional_fixed` | 1 | 1/1 | `land_pct_median` | 75.000 | 75.000 | +0.000 |", report)
        self.assertTrue(any("recomputed on shared subset" in m for m in msgs))
        self.assertTrue(any("fallback_pixels_total" in m for m in msgs))
        self.assertIn("| `1337` | `map_biome_256_zoom1.0_dense_cold` | `fallback_pixels_total` | 0 | missing | N/A | — |", report)

        # Perf category mismatch always fails.
        cand_cat = make_summary(3)
        cand_cat["perf"]["1337"]["cases"]["micro_chunk_cold"]["category"] = "streaming"
        cand_cat["perf"]["1337"]["cases"]["micro_chunk_cold"]["stats"]["count"] = 256
        rc_cat, _, msgs_cat = wa.compare_summaries(make_summary(3), cand_cat, allow_partial=True)
        self.assertNotEqual(rc_cat, 0)
        self.assertTrue(any("category mismatch" in m for m in msgs_cat))

    def test_p2_01_strict_completeness_and_partial_warnings(self) -> None:
        base = make_summary(3)

        # 1. Missing region_stats on map_region -> strict fail, partial warn.
        cand_no_rs = make_summary(3)
        del cand_no_rs["perf"]["1337"]["cases"]["map_biome_256_zoom1.0_dense_cold"]["region_stats"]
        rc_s, _, msgs_s = wa.compare_summaries(base, cand_no_rs, allow_partial=False)
        self.assertNotEqual(rc_s, 0)
        self.assertTrue(any("region_stats" in m for m in msgs_s))
        rc_p, rep_p, msgs_p = wa.compare_summaries(base, cand_no_rs, allow_partial=True)
        self.assertEqual(rc_p, 0)
        self.assertIn("PARTIAL COMPARISON", rep_p)
        self.assertTrue(any("region_stats" in m for m in msgs_p))

        # 2. Missing fallback_pixels_total -> strict fail, partial warn.
        cand_no_fb = make_summary(3)
        del cand_no_fb["perf"]["1337"]["cases"]["map_biome_256_zoom1.0_dense_cold"]["region_stats"]["fallback_pixels_total"]
        rc_s, _, _ = wa.compare_summaries(base, cand_no_fb, allow_partial=False)
        self.assertNotEqual(rc_s, 0)
        rc_p, rep_p, _ = wa.compare_summaries(base, cand_no_fb, allow_partial=True)
        self.assertEqual(rc_p, 0)
        self.assertIn("PARTIAL COMPARISON", rep_p)

        # 3. Negative fallback_pixels_total -> fails BOTH strict and partial.
        cand_neg_fb = make_summary(3)
        cand_neg_fb["perf"]["1337"]["cases"]["map_biome_256_zoom1.0_dense_cold"]["region_stats"]["fallback_pixels_total"] = -1
        rc_neg, _, msgs_neg = wa.compare_summaries(base, cand_neg_fb, allow_partial=True)
        self.assertNotEqual(rc_neg, 0)
        self.assertTrue(any("fallback_pixels_total" in m for m in msgs_neg))

        # 4. Missing required memory metric -> strict fail, partial warn.
        cand_no_mem = make_summary(3)
        del cand_no_mem["perf"]["1337"]["memory_bytes"]["process_peak_rss"]
        rc_s, _, msgs_s = wa.compare_summaries(base, cand_no_mem, allow_partial=False)
        self.assertNotEqual(rc_s, 0)
        self.assertTrue(any("process_peak_rss" in m for m in msgs_s))
        rc_p, rep_p, msgs_p = wa.compare_summaries(base, cand_no_mem, allow_partial=True)
        self.assertEqual(rc_p, 0)
        self.assertIn("PARTIAL COMPARISON", rep_p)
        self.assertIn("| `1337` | `process_peak_rss` | `process_peak_rss` | 16000000 | missing | N/A |", rep_p)

        # 5. Missing biomes distribution -> strict fail, partial warn + paired-only biome comparison.
        cand_no_bio = make_summary(3)
        del cand_no_bio["windows"]["macro_s1337_origin"]["biomes"]
        rc_s, _, msgs_s = wa.compare_summaries(base, cand_no_bio, allow_partial=False)
        self.assertNotEqual(rc_s, 0)
        self.assertTrue(any("biomes" in m for m in msgs_s))
        rc_p, rep_p, msgs_p = wa.compare_summaries(base, cand_no_bio, allow_partial=True)
        self.assertEqual(rc_p, 0)
        self.assertIn("PARTIAL COMPARISON", rep_p)
        self.assertTrue(any("missing required 'biomes'" in m for m in msgs_p))

        # 6. Duplicate biome id -> fails BOTH strict and partial.
        cand_dup_bio = make_summary(3)
        cand_dup_bio["windows"]["macro_s1337_origin"]["biomes"]["Plains"]["id"] = 4
        rc_dup, _, msgs_dup = wa.compare_summaries(base, cand_dup_bio, allow_partial=True)
        self.assertNotEqual(rc_dup, 0)
        self.assertTrue(any("duplicate biome id" in m for m in msgs_dup))

    def test_p2_02_empty_distributions_excluded_and_coverage_tracked(self) -> None:
        # Mandatory 4-window test case: A(85, 100), B(95, 100), C(0, 0), D(0, 0) -> defined=2, median=90.0.
        wa_win = make_window("w_a", "fixed", "regional", 1337)
        wb_win = make_window("w_b", "fixed", "regional", 42)
        wc_win = make_window("w_c", "fixed", "regional", 1337)
        wd_win = make_window("w_d", "fixed", "regional", 42)

        wa_win["relief"]["height_land"] = {"count": 100, "p50": 85.0, "p95": 110.0, "p99": 120.0, "max": 130.0}
        wb_win["relief"]["height_land"] = {"count": 100, "p50": 95.0, "p95": 130.0, "p99": 140.0, "max": 150.0}
        wc_win["relief"]["height_land"] = {"count": 0, "p50": 0.0, "p95": 0.0, "p99": 0.0, "max": 0.0}
        wd_win["relief"]["height_land"] = {"count": 0, "p50": 0.0, "p95": 0.0, "p99": 0.0, "max": 0.0}
        wc_win["relief"]["land_above_160_pct"] = 0.0
        wd_win["relief"]["land_above_160_pct"] = 0.0

        # Genuine measured zero on prominence (must be preserved) vs unavailable slope/chains.
        wa_win["relief"]["prominence_available"] = True
        wa_win["relief"]["peaks_above_30_per_km2"] = 0.0
        wb_win["relief"]["prominence_available"] = True
        wb_win["relief"]["peaks_above_30_per_km2"] = 0.0
        wc_win["relief"]["prominence_available"] = False
        wd_win["relief"]["prominence_available"] = False

        wc_win["relief"]["slope_available"] = False
        wd_win["relief"]["slope_max_delta"]["count"] = 0
        wc_win["relief"]["local_relief_available"] = False
        wd_win["hydrology"]["drainage_graph_exact"]["chain_length_blocks"]["count"] = 0

        agg = wa.aggregate_group([wa_win, wb_win, wc_win, wd_win])
        self.assertEqual(agg["window_count"], 4)
        self.assertEqual(agg["height_land_defined_windows"], 2)
        self.assertEqual(agg["height_land_p50_median"], 90.0)
        self.assertEqual(agg["prominence_defined_windows"], 2)
        self.assertEqual(agg["peaks_above_30_per_km2_median"], 0.0)
        self.assertEqual(agg["slope_defined_windows"], 2)
        self.assertEqual(agg["local_relief_defined_windows"], 3)
        self.assertEqual(agg["chain_length_defined_windows"], 3)

        # Entirely unavailable population -> None.
        agg_empty = wa.aggregate_group([wc_win, wd_win])
        self.assertEqual(agg_empty["height_land_defined_windows"], 0)
        self.assertIsNone(agg_empty["height_land_p50_median"])
        self.assertIsNone(agg_empty["land_above_160_pct_median"])
        self.assertIsNone(agg_empty["peaks_above_30_per_km2_median"])

        # Coverage shift between baseline and candidate surfaced explicitly in A/B report.
        base = make_summary(3)
        cand = make_summary(4)
        cand["windows"]["regional_s1337_origin"]["relief"]["height_land"]["count"] = 0
        cand["aggregates"] = {
            b: wa.aggregate_group(ws)
            for b, ws in wa._group_windows_by_bucket(cand["windows"]).items()
        }
        rc, report, msgs = wa.compare_summaries(base, cand, allow_partial=False)
        self.assertEqual(rc, 0, f"expected valid comparison with coverage shift, got {msgs}")
        self.assertIn("STATISTICAL COVERAGE SHIFT", report)
        self.assertIn("height_land_defined_windows", report)
        self.assertIn("| `regional_fixed` | 1 | 1/0 | `height_land_p50_median` | 80.000 | N/A | N/A |", report)

    def test_p3_01_malformed_json_types_never_raise_unhandled_exceptions(self) -> None:
        base = make_summary(3)
        malformed_docs = [
            [],
            "not-an-object",
            {"schema_version": []},
            {"schema_version": {}},
            {"schema_version": True},
            {"schema_version": 2, "quantile_method": "nearest_rank", "generator_version": 3, "aggregates": None, "windows": {}},
            {"schema_version": 2, "quantile_method": "nearest_rank", "generator_version": 3, "aggregates": [], "windows": {}},
        ]
        for bad in malformed_docs:
            rc, _, msgs = wa.compare_summaries(base, bad, allow_partial=True)
            self.assertNotEqual(rc, 0, f"malformed doc should fail: {bad!r}")
            self.assertTrue(len(msgs) > 0)

        # Nested malformed schema_version in window & perf + huge int OverflowError guard.
        for bad_sv in ([], {}, True):
            c_win = make_summary(3)
            c_win["windows"]["regional_s1337_origin"]["schema_version"] = bad_sv
            rc, _, msgs = wa.compare_summaries(base, c_win, allow_partial=True)
            self.assertNotEqual(rc, 0)
            self.assertTrue(any("schema_version" in m for m in msgs))

            c_perf = make_summary(3)
            c_perf["perf"]["1337"]["schema_version"] = bad_sv
            rc, _, msgs = wa.compare_summaries(base, c_perf, allow_partial=True)
            self.assertNotEqual(rc, 0)
            self.assertTrue(any("schema_version" in m for m in msgs))

        c_ovf = make_summary(3)
        c_ovf["windows"]["regional_s1337_origin"]["relief"]["height_land"]["p50"] = 10 ** 400
        rc, _, msgs = wa.compare_summaries(base, c_ovf, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("finite" in m for m in msgs))

    def test_p2_01_biome_distribution_internal_completeness(self) -> None:
        base = make_summary(3)

        # 1. Deleting a non-zero biome (amputated distribution) fails strict AND partial.
        c_del = make_summary(3)
        del c_del["windows"]["macro_s1337_origin"]["biomes"]["Ice Spikes"]
        for partial in (False, True):
            rc, _, msgs = wa.compare_summaries(base, c_del, allow_partial=partial)
            self.assertNotEqual(rc, 0)
            self.assertTrue(any("biome samples sum" in m for m in msgs))

        # 2. Sample sum < expected window samples fails strict AND partial.
        c_low = make_summary(3)
        c_low["windows"]["macro_s1337_origin"]["biomes"]["Ocean"]["samples"] = 1000
        c_low["windows"]["macro_s1337_origin"]["biomes"]["Ocean"]["coverage_pct"] = round(100.0 * 1000 / 4096, 4)
        rc, _, msgs = wa.compare_summaries(base, c_low, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("biome samples sum" in m for m in msgs))

        # 3. Sample sum > expected window samples fails strict AND partial.
        c_hi = make_summary(3)
        c_hi["windows"]["macro_s1337_origin"]["biomes"]["Ocean"]["samples"] = 1048
        c_hi["windows"]["macro_s1337_origin"]["biomes"]["Ocean"]["coverage_pct"] = round(100.0 * 1048 / 4096, 4)
        rc, _, msgs = wa.compare_summaries(base, c_hi, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("biome samples sum" in m for m in msgs))

        # 4. Missing samples field fails strict AND partial.
        c_nosamp = make_summary(3)
        del c_nosamp["windows"]["macro_s1337_origin"]["biomes"]["Ocean"]["samples"]
        rc, _, msgs = wa.compare_summaries(base, c_nosamp, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("samples" in m for m in msgs))

        # 5. Negative or wrong-typed samples fails strict AND partial.
        for bad_s in (-1, True, 10.5, "1024"):
            c_bads = make_summary(3)
            c_bads["windows"]["macro_s1337_origin"]["biomes"]["Ocean"]["samples"] = bad_s
            rc, _, msgs = wa.compare_summaries(base, c_bads, allow_partial=True)
            self.assertNotEqual(rc, 0, f"bad samples={bad_s!r} must fail")
            self.assertTrue(any("samples" in m for m in msgs))

        # 6. coverage_pct inconsistent with samples fails strict AND partial.
        c_badcov = make_summary(3)
        c_badcov["windows"]["macro_s1337_origin"]["biomes"]["Ocean"]["coverage_pct"] = 25.5
        rc, _, msgs = wa.compare_summaries(base, c_badcov, allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("inconsistent with samples" in m for m in msgs))

        # 7. Valid distribution with 4-decimal rounding (non-exact thirds) passes.
        c_round = make_summary(4)
        c_round["windows"]["macro_s1337_origin"]["biomes"] = {
            "Ocean": {"id": 4, "samples": 1365, "coverage_pct": round(100.0 * 1365 / 4096, 4)},
            "Plains": {"id": 6, "samples": 1365, "coverage_pct": round(100.0 * 1365 / 4096, 4)},
            "Forest": {"id": 7, "samples": 1366, "coverage_pct": round(100.0 * 1366 / 4096, 4)},
        }
        rc, _, msgs = wa.compare_summaries(base, c_round, allow_partial=False)
        self.assertEqual(rc, 0, f"rounded valid distribution should pass, got {msgs}")

        # 8. Valid distribution with 0-sample/0% biomes + brand-new v4 biome passes.
        c_v4 = make_summary(4)
        c_v4["windows"]["macro_s1337_origin"]["biomes"] = {
            "Ocean": {"id": 4, "samples": 1024, "coverage_pct": 25.0},
            "Plains": {"id": 6, "samples": 2000, "coverage_pct": round(100.0 * 2000 / 4096, 4)},
            "Forest": {"id": 7, "samples": 984, "coverage_pct": round(100.0 * 984 / 4096, 4)},
            "Ice Spikes": {"id": 3, "samples": 0, "coverage_pct": 0.0},
            "Oasis": {"id": 28, "samples": 20, "coverage_pct": round(100.0 * 20 / 4096, 4)},
            "Alpine Meadow": {"id": 31, "samples": 68, "coverage_pct": round(100.0 * 68 / 4096, 4)},
        }
        rc, report, msgs = wa.compare_summaries(base, c_v4, allow_partial=False)
        self.assertEqual(rc, 0, f"v4 new biome + zero biome should pass, got {msgs}")
        self.assertIn("Alpine Meadow", report)
        self.assertIn("NEW", report)
        self.assertIn("DISAPPEARED", report)

    def test_p3_01_memory_bytes_none_in_partial_and_strict_modes(self) -> None:
        # 1. memory_bytes=None in strict mode -> fails.
        base = make_summary(3)
        cand = make_summary(3)
        cand["perf"]["1337"]["memory_bytes"] = None
        rc_s, _, msgs_s = wa.compare_summaries(base, cand, allow_partial=False)
        self.assertNotEqual(rc_s, 0)
        self.assertTrue(any("memory_bytes" in m for m in msgs_s))

        # 2. memory_bytes=None on candidate in partial mode -> succeeds with PARTIAL + missing.
        rc_c, rep_c, msgs_c = wa.compare_summaries(base, cand, allow_partial=True)
        self.assertEqual(rc_c, 0, f"expected partial pass, got {msgs_c}")
        self.assertIn("PARTIAL COMPARISON", rep_c)
        self.assertIn("| `1337` | `process_peak_rss` | `process_peak_rss` | 16000000 | missing | N/A |", rep_c)

        # 3. memory_bytes=None on baseline in partial mode -> succeeds with PARTIAL + missing.
        base_none = make_summary(3)
        base_none["perf"]["1337"]["memory_bytes"] = None
        rc_b, rep_b, msgs_b = wa.compare_summaries(base_none, make_summary(3), allow_partial=True)
        self.assertEqual(rc_b, 0, f"expected partial pass, got {msgs_b}")
        self.assertIn("PARTIAL COMPARISON", rep_b)
        self.assertIn("| `1337` | `process_peak_rss` | `process_peak_rss` | missing | 16000000 | N/A |", rep_b)

        # 4. memory_bytes=None on BOTH sides in partial mode -> succeeds with missing | missing | N/A.
        rc_both, rep_both, msgs_both = wa.compare_summaries(base_none, cand, allow_partial=True)
        self.assertEqual(rc_both, 0, f"expected partial pass, got {msgs_both}")
        self.assertIn("PARTIAL COMPARISON", rep_both)
        self.assertIn("| `1337` | `process_peak_rss` | `process_peak_rss` | missing | missing | N/A |", rep_both)

        # 5. Malformed memory_bytes (list/str) in partial mode -> still fails.
        for bad_mem in ([], "invalid", 123):
            c_bad = make_summary(3)
            c_bad["perf"]["1337"]["memory_bytes"] = bad_mem
            rc_bad, _, msgs_bad = wa.compare_summaries(base, c_bad, allow_partial=True)
            self.assertNotEqual(rc_bad, 0)
            self.assertTrue(any("memory_bytes" in m for m in msgs_bad))

    def test_p3_06_strict_v4_memory_validation(self) -> None:
        base_v3 = make_summary(3)
        base_v4 = make_summary(4)
        cand_v4 = make_summary(4)

        # 1. Valid historical v3 report -> accepted.
        rc, _, msgs = wa.compare_summaries(base_v3, make_summary(3), allow_partial=False)
        self.assertEqual(rc, 0, f"v3/v3 strict failed: {msgs}")

        # 2. Complete & consistent v4 report -> accepted.
        rc, _, msgs = wa.compare_summaries(base_v4, cand_v4, allow_partial=False)
        self.assertEqual(rc, 0, f"v4/v4 strict failed: {msgs}")

        # 3. Valid v3 vs valid v4 -> accepted.
        rc, _, msgs = wa.compare_summaries(base_v3, cand_v4, allow_partial=False)
        self.assertEqual(rc, 0, f"v3/v4 strict failed: {msgs}")

        # 4. v4 missing province_cache_per_worker -> rejected in strict, PARTIAL in allow_partial.
        c_no_prov = make_summary(4)
        del c_no_prov["perf"]["1337"]["memory_bytes"]["province_cache_per_worker"]
        rc, _, msgs = wa.compare_summaries(base_v4, c_no_prov, allow_partial=False)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("province_cache_per_worker" in m for m in msgs))
        rc_p, rep_p, msgs_p = wa.compare_summaries(base_v4, c_no_prov, allow_partial=True)
        self.assertEqual(rc_p, 0, f"expected partial pass, got {msgs_p}")
        self.assertIn("PARTIAL COMPARISON", rep_p)

        # 5. v4 missing worldgen_cache_total_per_worker -> rejected in strict.
        c_no_tot = make_summary(4)
        del c_no_tot["perf"]["1337"]["memory_bytes"]["worldgen_cache_total_per_worker"]
        rc, _, msgs = wa.compare_summaries(base_v4, c_no_tot, allow_partial=False)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("worldgen_cache_total_per_worker" in m for m in msgs))

        # 6. v4 mandatory metric set to null -> rejected in strict.
        for key in ("province_cache_per_worker", "worldgen_cache_total_per_worker"):
            c_null = make_summary(4)
            c_null["perf"]["1337"]["memory_bytes"][key] = None
            rc, _, msgs = wa.compare_summaries(base_v4, c_null, allow_partial=False)
            self.assertNotEqual(rc, 0, f"null {key} must fail strict")
            self.assertTrue(any(key in m for m in msgs))

        # 7. v4 inconsistent total -> rejected in BOTH strict AND allow_partial.
        c_bad_sum = make_summary(4)
        c_bad_sum["perf"]["1337"]["memory_bytes"]["worldgen_cache_total_per_worker"] = 99999
        for partial in (False, True):
            rc, _, msgs = wa.compare_summaries(base_v4, c_bad_sum, allow_partial=partial)
            self.assertNotEqual(rc, 0, f"inconsistent total must fail (allow_partial={partial})")
            self.assertTrue(any("inconsistent" in m for m in msgs))

        # 8. Negative value -> rejected in strict and allow_partial.
        c_neg = make_summary(4)
        c_neg["perf"]["1337"]["memory_bytes"]["province_cache_per_worker"] = -1
        for partial in (False, True):
            rc, _, msgs = wa.compare_summaries(base_v4, c_neg, allow_partial=partial)
            self.assertNotEqual(rc, 0)
            self.assertTrue(any("non-negative integer" in m for m in msgs))

    def test_pj01_v11_worker_cache_composition(self) -> None:
        """Phase J (#348): the strict memory gate must cover the whole v4 ladder.

        Before this fix `WORKER_CACHE_COMPONENTS_BY_VERSION` only knew generator 4,
        so every later version silently skipped the sum == total check.
        """
        # 1. Final v4 report with drainage + province + geology -> accepted.
        v11 = make_summary(11)
        rc, _, msgs = wa.compare_summaries(v11, copy.deepcopy(v11), allow_partial=False)
        self.assertEqual(rc, 0, f"v11/v11 strict failed: {msgs}")

        # 2. Geology excluded from the total -> rejected in both modes.
        v11_bad_total = make_summary(11)
        v11_bad_total["perf"]["1337"]["memory_bytes"]["worldgen_cache_total_per_worker"] -= 516
        for partial in (False, True):
            rc, _, msgs = wa.compare_summaries(v11, v11_bad_total, allow_partial=partial)
            self.assertNotEqual(rc, 0, f"inconsistent v11 total must fail (allow_partial={partial})")
            self.assertTrue(any("inconsistent" in m for m in msgs), msgs)

        # 3. Missing geology component -> strict rejection, PARTIAL otherwise.
        v11_no_geology = make_summary(11)
        del v11_no_geology["perf"]["1337"]["memory_bytes"]["geology_cache_per_worker"]
        rc, _, msgs = wa.compare_summaries(v11, v11_no_geology, allow_partial=False)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("geology_cache_per_worker" in m for m in msgs), msgs)
        rc, rep, msgs = wa.compare_summaries(v11, v11_no_geology, allow_partial=True)
        self.assertEqual(rc, 0, f"expected partial pass, got {msgs}")
        self.assertIn("PARTIAL COMPARISON", rep)

        # 4. Every generator of the ladder keeps its own composition: v3 has no
        #    province/geology caches at all, 4-7 have two components, 8+ have three.
        for gen_v in (3, 4, 5, 6, 7, 8, 9, 10, 11):
            with self.subTest(gen_v=gen_v):
                hist = make_summary(gen_v)
                rc, _, msgs = wa.compare_summaries(hist, copy.deepcopy(hist), allow_partial=False)
                self.assertEqual(rc, 0, f"gen {gen_v} strict failed: {msgs}")

    def test_p3_01_v3_hydrology_cross_validation(self) -> None:
        def make_v3_summary() -> dict:
            s = make_summary(4)
            for w in s["windows"].values():
                w["schema_version"] = 3
                g = w["hydrology"]["drainage_graph_exact"]
                g.update(
                    active_links=18,
                    links_by_order=[10, 4, 3, 1],
                    active_chains=10,
                    headwaters=10,
                    ocean_outlets=2,
                    inland_terminal_lakes=2,
                    chains_to_connected_lake_ge_2000=2,
                    chains_to_unmeasured_lake=0,
                    lake_measurements_succeeded=2,
                    lake_measurements_empty=0,
                    lake_measurements_failed=0,
                    lake_measurement_status="complete",
                    open_tarns=1,
                    discharge_cap=24,
                    discharge_saturation_pct=20.0,
                    chain_reaching_ocean_pct=50.0,
                    chain_terminating_inland_pct=50.0,
                    chain_reaching_ocean_or_connected_lake_pct=70.0,
                    discharge_histogram=[0] * 23 + [16, 4],
                    flow_histogram_active=[0] * 23 + [16, 4],
                    longest_chain={"present": True, "truncated": False, "hops": 4, "length_blocks": 480.0},
                )
                g["chain_length_blocks"] = {"count": 10, "p50": 160.0, "p90": 320.0, "max": 480.0}
                g["active_flow_saturation"]["flow_cap_value"] = 24
                for key in wa.WATER_DISTRIBUTIONS:
                    cnt = 18 if key == "nominal_width_blocks" else 2
                    g[key] = {"count": cnt, "min": 1.0, "p50": 1.0, "p90": 2.0, "p99": 2.0, "max": 2.0, "mean": 1.5, "stddev": 0.5}
                w["hydrology"]["drainage_graph_exact"] = g
            for grp_name, grp in list(s["aggregates"].items()):
                preset, pgroup = grp_name.split("_", 1)
                subset = [w for w in s["windows"].values() if w["window"]["preset"] == preset and w["protocol_group"] == pgroup]
                s["aggregates"][grp_name] = wa.aggregate_group(subset)
            return s

        base_v2 = make_summary(3)
        base_v3 = make_v3_summary()

        # Valid v2 vs v2 and v3 vs v3 pass strictly; v2 <-> v3 pass with allow_partial=True.
        for a, b in ((base_v2, make_summary(3)), (base_v3, make_v3_summary())):
            rc, _, msgs = wa.compare_summaries(a, b, allow_partial=False)
            self.assertEqual(rc, 0, f"expected strict valid comparison, got {msgs}")
        for a, b in ((base_v2, base_v3), (base_v3, base_v2)):
            rc, rep, msgs = wa.compare_summaries(a, b, allow_partial=True)
            self.assertEqual(rc, 0, f"expected v2/v3 partial comparison, got {msgs}")
            self.assertIn("PARTIAL COMPARISON", rep)

        def mutate_cand(fn) -> dict:
            c = make_v3_summary()
            g = next(iter(c["windows"].values()))["hydrology"]["drainage_graph_exact"]
            fn(g)
            for grp_name in list(c["aggregates"].keys()):
                preset, pgroup = grp_name.split("_", 1)
                subset = [w for w in c["windows"].values() if w["window"]["preset"] == preset and w["protocol_group"] == pgroup]
                c["aggregates"][grp_name] = wa.aggregate_group(subset)
            return c

        # 1. Incorrect active_flow_saturation percentage.
        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(lambda g: g["active_flow_saturation"].update(saturation_pct=99.0)))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("active_flow_saturation.saturation_pct" in m for m in msgs))

        # 2. active_flow_saturation disagrees with flow_histogram_active or active_nodes.
        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(lambda g: g["active_flow_saturation"].update(saturated_active_nodes=5, saturation_pct=25.0)))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("flow_histogram_active" in m for m in msgs))

        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(lambda g: g["active_flow_saturation"].update(active_nodes=19)))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("active_flow_saturation.active_nodes" in m for m in msgs))

        # 3. nominal_width_blocks.count != active_links.
        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(lambda g: g["nominal_width_blocks"].update(count=17)))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("nominal_width_blocks.count" in m for m in msgs))

        # 4. lake_area / lake_depth population mismatch and lake count vs terminal lakes mismatch.
        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(lambda g: g["lake_depth"].update(count=1)))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("lake_area.count" in m for m in msgs))

        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(lambda g: g.update(inland_terminal_lakes=5)))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("inland_terminal_lakes" in m for m in msgs))

        # 5. open_tarns > active_links.
        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(lambda g: g.update(open_tarns=19)))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("open_tarns" in m for m in msgs))

        # 6. Invalid quantiles: non-monotonic, mean out of bounds, or empty distribution with non-zero stats.
        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(lambda g: g["excavation"].update(p90=5.0, p99=3.0)))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("invalid excavation quantiles" in m for m in msgs))

        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(lambda g: g["excavation"].update(mean=10.0)))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("outside [min, max]" in m for m in msgs))

        def empty_nonzero(g: dict) -> None:
            g["inland_terminal_lakes"] = 0
            g["lake_measurements_succeeded"] = 0
            g["lake_measurement_status"] = "none"
            g["lake_area"] = {"count": 0, "min": 0.0, "p50": 5.0, "p90": 5.0, "p99": 5.0, "max": 5.0, "mean": 5.0, "stddev": 0.0}
            g["lake_depth"] = {"count": 0, "min": 0.0, "p50": 0.0, "p90": 0.0, "p99": 0.0, "max": 0.0, "mean": 0.0, "stddev": 0.0}

        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(empty_nonzero))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("count=0" in m for m in msgs))

        # 7. Unavailable / failed lake measurements: rejected in strict mode, never turned into 0 in partial mode.
        def unmeasured_valid(g: dict) -> None:
            g["inland_terminal_lakes"] = 2
            g["lake_measurements_succeeded"] = 1
            g["lake_measurements_failed"] = 1
            g["lake_measurement_status"] = "partial"
            g["chains_to_unmeasured_lake"] = 1
            g["chains_to_connected_lake_ge_2000"] = 1
            g["chain_reaching_ocean_or_connected_lake_pct"] = None
            g["lake_area"]["count"] = 1
            g["lake_depth"]["count"] = 1

        c_unm = mutate_cand(unmeasured_valid)
        rc, _, msgs = wa.compare_summaries(base_v3, c_unm, allow_partial=False)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("unmeasured" in m or "failed/unavailable" in m for m in msgs))

        rc_p, rep_p, _ = wa.compare_summaries(base_v3, c_unm, allow_partial=True)
        self.assertEqual(rc_p, 0)
        self.assertIn("PARTIAL COMPARISON", rep_p)
        # connected_lake_ge_2000_pct must NOT be emitted as a numeric percentage when unmeasured lakes exist.
        self.assertNotIn("| `macro_s1337_origin` | `connected_lake_ge_2000_pct` | 20.000 | 10.000 |", rep_p)
        self.assertNotIn("| `macro_s1337_origin` | `connected_lake_ge_2000_pct` | 20.000 | 0.000 |", rep_p)
        self.assertIn("| `macro_s1337_origin` | `connected_lake_ge_2000_pct` | 20.000 | N/A |", rep_p)

        # Unmeasured lakes with non-null combined arrival percentage -> always rejected.
        def unmeasured_fake_pct(g: dict) -> None:
            unmeasured_valid(g)
            g["chain_reaching_ocean_or_connected_lake_pct"] = 60.0

        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(unmeasured_fake_pct), allow_partial=True)
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("must be null" in m for m in msgs))

        # 8. Inconsistent chain arrival metrics.
        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(lambda g: g.update(chains_to_connected_lake_ge_2000=6)))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("exceed chain_terminating_inland_pct" in m for m in msgs))

        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(lambda g: g.update(chain_terminating_inland_pct=60.0)))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("invalid chain arrival percentages" in m for m in msgs))

        rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(lambda g: g.update(headwaters=9)))
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("headwaters" in m for m in msgs))

        # 9. P3-01 truncated chain scenarios:
        # 9a. All chains reach outlets (truncated_chains=0, longest.truncated=False) -> accepted.
        rc, _, msgs = wa.compare_summaries(
            base_v3,
            mutate_cand(lambda g: g.update(truncated_chains=0, chain_reaching_ocean_pct=50.0, chain_terminating_inland_pct=50.0)),
        )
        self.assertEqual(rc, 0, f"all-outlet v3 must pass, got {msgs}")

        # 9b. Longest chain not truncated, another chain truncated (both explicit truncated_chains and legacy omitted) -> accepted.
        for cand_fn in (
            lambda g: g.update(truncated_chains=1, chain_reaching_ocean_pct=50.0, chain_terminating_inland_pct=40.0),
            lambda g: g.update(chain_reaching_ocean_pct=50.0, chain_terminating_inland_pct=40.0),
        ):
            rc, _, msgs = wa.compare_summaries(base_v3, mutate_cand(cand_fn))
            self.assertEqual(rc, 0, f"non-longest truncated chain must be accepted, got {msgs}")

        # 9c. Longest chain truncated -> accepted.
        rc, _, msgs = wa.compare_summaries(
            base_v3,
            mutate_cand(
                lambda g: g.update(
                    truncated_chains=1,
                    chain_reaching_ocean_pct=40.0,
                    chain_terminating_inland_pct=50.0,
                    chain_reaching_ocean_or_connected_lake_pct=60.0,
                    longest_chain={"present": True, "truncated": True, "hops": 64, "length_blocks": 480.0},
                )
            ),
        )
        self.assertEqual(rc, 0, f"longest-truncated chain must be accepted, got {msgs}")

        # 9d. Termination percentages > 100% -> rejected.
        rc, _, msgs = wa.compare_summaries(
            base_v3,
            mutate_cand(lambda g: g.update(chain_reaching_ocean_pct=60.0, chain_terminating_inland_pct=50.0)),
        )
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("invalid chain arrival percentages" in m for m in msgs))

        # 9e. Inconsistent termination accounting -> rejected.
        rc, _, msgs = wa.compare_summaries(
            base_v3,
            mutate_cand(lambda g: g.update(truncated_chains=1, chain_reaching_ocean_pct=50.0, chain_terminating_inland_pct=50.0)),
        )
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("inconsistent chain termination accounting" in m for m in msgs))

        rc, _, msgs = wa.compare_summaries(
            base_v3,
            mutate_cand(lambda g: g.update(truncated_chains=11)),
        )
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("invalid truncated_chains" in m for m in msgs))

        rc, _, msgs = wa.compare_summaries(
            base_v3,
            mutate_cand(
                lambda g: g.update(
                    truncated_chains=0,
                    longest_chain={"present": True, "truncated": True, "hops": 64, "length_blocks": 480.0},
                )
            ),
        )
        self.assertNotEqual(rc, 0)
        self.assertTrue(any("conflicts with longest_chain.truncated" in m for m in msgs))

    def test_committed_v3_to_v4_partial_comparison_hides_no_population(self) -> None:
        """§9.2: `--allow-partial` tolerates metric gaps, never a lost population.

        The historical v3 report predates the Phase E water metrics and the Phase J
        aggregates, so the cross-version run is partial by construction. Window
        identity, the window set, the perf seeds and the aggregate buckets must all
        still match, otherwise a partial run could hide a dropped seed or window.
        """
        fixtures = Path(__file__).resolve().parent / "fixtures"
        base = json.loads((fixtures / "worldgen-v3-baseline.json").read_text(encoding="utf-8"))
        cand = json.loads((fixtures / "worldgen-v4-baseline.json").read_text(encoding="utf-8"))
        rc, report, msgs = wa.compare_summaries(base, cand, allow_partial=True)
        self.assertEqual(rc, 0, msgs[:3])
        self.assertIn("PARTIAL COMPARISON", report)
        self.assertEqual(set(base["windows"]), set(cand["windows"]))
        self.assertEqual(set(base["perf"]), set(cand["perf"]))
        self.assertEqual(set(base["aggregates"]), set(cand["aggregates"]))
        population = [
            m
            for m in msgs
            if "window" in m or "perf seed" in m or "bucket" in m
        ]
        self.assertEqual(population, [], "partial mode must not lose a window, seed or bucket")
        self.assertTrue(all("missing metric" in m for m in msgs), msgs[:3])


if __name__ == "__main__":
    unittest.main(verbosity=2)
