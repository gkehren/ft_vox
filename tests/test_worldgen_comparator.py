#!/usr/bin/env python3
"""Automated unit tests for the strict Worldgen A/B comparator (P2-01, issue #339)."""

from __future__ import annotations

import copy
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
            "terrestrial_interior_area_blocks2": {"p50": 128.0, "p90": 1024.0},
            "terrestrial_single_sample_fraction": 0.25,
            "terrestrial_boundary_transition_rate": 0.15,
            "effective_biome_count": 8.0,
        },
        "relief": {
            "height_land": {"p50": 80.0, "p95": 120.0, "p99": 140.0, "max": 180.0},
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
                "raster_links_tested": 2 if step == 1 else 0,
                "raster_links_connected": 2 if step == 1 else 0,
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
            "map_biome_256_zoom1.0_dense_cold": {
                "category": "map_region",
                "unit": "ms/map",
                "p95_representative": True,
                "p99_representative": False,
                "failed_calls": 0,
                "stats": {"count": 20, "p50": 10.0, "p95": 11.0, "p99": 11.5, "max": 11.5},
            },
        },
    }


def make_summary(gen_v: int = 3) -> dict:
    w_fix = make_window("regional_s1337_origin", "fixed", "regional", 1337, (0, 0), 8, gen_v, True)
    w_extra = make_window("regional_s42_southeast", "fixed_extra", "regional", 42, (2560, -2560), 8, gen_v, False)
    w_loc = make_window("local_s1337_river_steps", "fixed", "local", 1337, (464, -224), 1, gen_v, False)
    wins = {
        w_fix["protocol_id"]: w_fix,
        w_extra["protocol_id"]: w_extra,
        w_loc["protocol_id"]: w_loc,
    }
    return {
        "schema_version": 2,
        "quantile_method": "nearest_rank",
        "generator_version": gen_v,
        "fixed_seeds": [1337, 42],
        "held_out_seeds": [],
        "aggregates": {
            "regional_fixed": wa.aggregate_group([w_fix]),
            "regional_fixed_extra": wa.aggregate_group([w_extra]),
            "local_fixed": wa.aggregate_group([w_loc]),
        },
        "windows": wins,
        "perf": {"1337": make_perf(1337, gen_v)},
    }


class WorldgenComparatorTests(unittest.TestCase):
    def test_self_comparison_passes_and_includes_all_sections(self) -> None:
        base = make_summary(3)
        rc, report, msgs = wa.compare_summaries(base, copy.deepcopy(base), allow_partial=False)
        self.assertEqual(rc, 0, f"expected pass, got {msgs}")
        self.assertIn("regional_s42_southeast", report)
        self.assertIn("Base p99", report)
        self.assertIn("Cand Max", report)
        self.assertIn("Memory Accounting Deltas", report)
        self.assertIn("voxel.canopy_column_pct_median", report)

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

        # Perf config mismatch always fails.
        cand3 = make_summary(3)
        cand3["perf"]["1337"]["config"]["map_iterations"] = 5
        rc_c, _, msgs_c = wa.compare_summaries(base, cand3, allow_partial=True)
        self.assertNotEqual(rc_c, 0)
        self.assertTrue(any("config.map_iterations" in m for m in msgs_c))


if __name__ == "__main__":
    unittest.main(verbosity=2)
