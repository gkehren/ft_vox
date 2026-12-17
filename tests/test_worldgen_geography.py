"""Unit tests for tests/worldgen_geography.py (Phase B P3-04)."""

import csv
import json
import sys
import tempfile
import unittest
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import worldgen_geography as geo  # noqa: E402


def _write_case(directory: Path, width: int, height: int, step: int,
                grid_fn, *, seed: int = 1337, min_x: int = 0, min_z: int = 0,
                biomes=None, extra_rows=0, drop_rows=0, columns=None):
    directory.mkdir(parents=True, exist_ok=True)
    if biomes is None:
        biomes = {
            "Plains": {"id": 0},
            "Ocean": {"id": 1},
            "Frozen Ocean": {"id": 2},
            "Coral Reef": {"id": 3},
        }
    report = {
        "window": {
            "seed": seed,
            "width": width,
            "height": height,
            "step_blocks": step,
            "world_min_x": min_x,
            "world_min_z": min_z,
        },
        "biomes": biomes,
    }
    (directory / "report.json").write_text(json.dumps(report), encoding="utf-8")

    fieldnames = columns if columns is not None else ["x", "z", "biome", "region_id"]
    rows = []
    for z in range(height):
        for x in range(width):
            biome_id, region_id = grid_fn(x, z)
            rows.append({
                "x": min_x + x * step,
                "z": min_z + z * step,
                "biome": biome_id,
                "region_id": region_id,
            })
    if drop_rows:
        rows = rows[:-drop_rows]
    for k in range(extra_rows):
        rows.append({
            "x": min_x + k * step,
            "z": min_z,
            "biome": 0,
            "region_id": 1,
        })
    with (directory / "samples.csv").open("w", newline="", encoding="utf-8") as out:
        writer = csv.DictWriter(out, fieldnames=fieldnames, extrasaction="ignore")
        writer.writeheader()
        writer.writerows(rows)


class WorldgenGeographyTests(unittest.TestCase):
    def test_extent_prefers_area_not_length_or_widest_component(self):
        # Five-cell strip wins over a disconnected 2x2 square; no diagonal join.
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            _write_case(directory, 7, 3, 64, lambda x, z:
                        (0 if (z == 0 and x < 5) or (x >= 5 and z > 0) else 1, 0))
            result = geo.measure(directory)
            self.assertEqual(result["land_extent"],
                             {"width_km": 0.064, "samples": 5, "edge": True})
            self.assertEqual(result["sea_extent"]["width_km"], 0.128)

    def test_extent_holes_and_absence(self):
        ring = {(x, z) for x in range(1, 4) for z in range(1, 4)} - {(2, 2)}
        self.assertEqual(geo.largest_extent(list(geo._regions(ring, 5, 5)), 100),
                         {"width_km": 0.1, "samples": 8, "edge": False})
        self.assertIsNone(geo.largest_extent([], 64))

    def test_macro_summary_separates_absent_and_extra(self):
        from worldgen_analyzer import PROTOCOL_WINDOWS
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for spec in PROTOCOL_WINDOWS:
                if spec["preset"] != "macro":
                    continue
                directory = root / spec["id"]
                half = spec["size"] // 2 * spec["step"]
                _write_case(directory, spec["size"], spec["size"], spec["step"],
                            lambda x, z: (0, 0), seed=spec["seed"],
                            min_x=spec["center"][0]-half, min_z=spec["center"][1]-half)
                path = directory / "report.json"
                report = json.loads(path.read_text())
                report["generator_version"] = 11
                report["window"]["preset"] = "macro"
                path.write_text(json.dumps(report))
            groups = geo.macro_summary(root)["cohorts"]
            self.assertEqual(groups["fixed"]["land_extent"]["at_least_target"], 5)
            self.assertEqual(groups["held_out"]["sea_extent"]["total"], 3)
            self.assertIsNone(groups["fixed_extra"]["sea_extent"]["median_present_km"])
            report["window"]["world_min_x"] += 1
            path.write_text(json.dumps(report))
            with self.assertRaises(ValueError):
                geo.macro_summary(root)

    def test_four_connectivity_and_island_classification(self):
        # 12x12 grid, step=1000m (1 sample = 1.0 km^2):
        # - Edge-touching land block at x=0..1, z=0..4 (10 samples, boundary -> not an island)
        # - Enclosed small island 2x2 at x=3..4, z=2..3 (4 samples -> islands_4_to_63)
        # - Diagonal speck touching corner of small island at (5,4) and (6,5) (1+1 samples, 4-conn separate -> <4)
        # - Enclosed large island 8x8? Use a 20x20 grid so 8x8 fits with sea border.
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)

            def grid(x, z):
                # Edge-touching peninsula (10 samples)
                if x in (0, 1) and 0 <= z < 5:
                    return (0, 10)
                # Enclosed 2x2 island (4 samples)
                if 3 <= x <= 4 and 2 <= z <= 3:
                    return (0, 20)
                # Diagonal neighbors (1 sample each, must NOT merge with 2x2 island)
                if (x, z) in ((5, 4), (6, 5)):
                    return (0, 20)
                # Enclosed 8x8 island (64 samples)
                if 8 <= x <= 15 and 8 <= z <= 15:
                    return (0, 30)
                # Mix all three sea biome IDs (1=Ocean, 2=Frozen Ocean, 3=Coral Reef)
                sea_biome = 1 + ((x + z) % 3)
                return (sea_biome, 0 if (x == 19 and z == 19) else 40)

            _write_case(root, 20, 20, 1000, grid, seed=42, min_x=-5000, min_z=-5000)
            res = geo.measure(root)
            self.assertEqual(res["seed"], 42)
            # Total land = 10 + 4 + 2 + 64 = 80 out of 400 -> 20.0%
            self.assertEqual(res["land_pct"], 20.0)
            self.assertEqual(res["sea_pct"], 80.0)
            self.assertEqual(res["largest_land_km2"], 64.0)
            self.assertEqual(res["largest_land_share_pct"], 80.0)
            # Sea is one connected component of 320 samples across Ocean/Frozen Ocean/Coral Reef
            self.assertEqual(res["largest_sea_km2"], 320.0)
            self.assertEqual(res["islands_4_to_63_samples"], 1)
            self.assertEqual(res["islands_64_plus_samples"], 1)
            # Distinct non-zero provinces: {10, 20, 30, 40} -> 4
            self.assertEqual(res["provinces"], 4)

    def test_pure_ocean_and_pure_land(self):
        with tempfile.TemporaryDirectory() as tmp:
            ocean_dir = Path(tmp) / "ocean"
            _write_case(ocean_dir, 6, 6, 100, lambda x, z: (1, 7))
            ocean = geo.measure(ocean_dir)
            self.assertEqual(ocean["land_pct"], 0.0)
            self.assertEqual(ocean["largest_land_km2"], 0.0)
            self.assertEqual(ocean["largest_sea_km2"], 0.36)
            self.assertEqual(ocean["islands_4_to_63_samples"], 0)
            self.assertEqual(ocean["islands_64_plus_samples"], 0)
            self.assertEqual(ocean["provinces"], 1)

            land_dir = Path(tmp) / "land"
            _write_case(land_dir, 6, 6, 100, lambda x, z: (0, 9))
            land = geo.measure(land_dir)
            self.assertEqual(land["land_pct"], 100.0)
            self.assertEqual(land["largest_land_km2"], 0.36)
            self.assertEqual(land["largest_sea_km2"], 0.0)
            # Touches all four edges -> never counted as an enclosed island
            self.assertEqual(land["islands_4_to_63_samples"], 0)
            self.assertEqual(land["islands_64_plus_samples"], 0)

    def test_validation_errors(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)

            # Incomplete grid
            inc = root / "incomplete"
            _write_case(inc, 4, 4, 16, lambda x, z: (0, 1), drop_rows=1)
            with self.assertRaises(ValueError):
                geo.measure(inc)

            # Extra rows
            ext = root / "extra"
            _write_case(ext, 4, 4, 16, lambda x, z: (0, 1), extra_rows=1)
            with self.assertRaises(ValueError):
                geo.measure(ext)

            # Missing required column
            mis = root / "missing_col"
            _write_case(mis, 4, 4, 16, lambda x, z: (0, 1), columns=["x", "z", "biome"])
            with self.assertRaises(ValueError):
                geo.measure(mis)

            # Invalid dimensions
            bad_dim = root / "bad_dim"
            _write_case(bad_dim, 0, 4, 16, lambda x, z: (0, 1))
            with self.assertRaises(ValueError):
                geo.measure(bad_dim)

            # Missing ocean biome definitions
            no_sea = root / "no_sea"
            _write_case(no_sea, 4, 4, 16, lambda x, z: (0, 1), biomes={"Plains": {"id": 0}})
            with self.assertRaises(ValueError):
                geo.measure(no_sea)

            # Coordinate mismatch
            mismatch = root / "mismatch"
            _write_case(mismatch, 4, 4, 16, lambda x, z: (0, 1))
            csv_path = mismatch / "samples.csv"
            text = csv_path.read_text(encoding="utf-8").replace("0,0,0,1", "999,0,0,1", 1)
            csv_path.write_text(text, encoding="utf-8")
            with self.assertRaises(ValueError):
                geo.measure(mismatch)


if __name__ == "__main__":
    unittest.main(verbosity=2)
