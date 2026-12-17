"""WG-J4 synthetic checks: sampled cells, not component counts."""
import unittest

from worldgen_patch_bounds import estimate, summarize


class BoundsTests(unittest.TestCase):
    def test_patch_crossing_core_edge_is_measured_in_halo(self):
        grid = [None] * 49
        # Core is [2,4]². Three samples in core, one outside it, plus one
        # separate singleton. Median by core cells is 4*64.
        for i in [9, 16, 23, 30, 32]:
            grid[i] = 1
        result = estimate(grid, 7, 2, 8)
        self.assertEqual(result["core_land"], 4)
        self.assertEqual(result["censored_land"], 0)
        self.assertEqual(result["p50"], {"lower": 256, "upper": 256})

    def test_halo_only_cannot_outvote_core(self):
        grid = [None] * 49
        for i in [8, 9, 10, 11, 12, 16]:
            grid[i] = 1
        grid[24] = grid[25] = 2
        self.assertEqual(estimate(grid, 7, 2, 8)["p50"], {"lower": 128, "upper": 128})

    def test_open_edge_is_not_a_closed_patch(self):
        row = estimate([0] * 25, 5, 1, 8)
        self.assertEqual(row["censored_land"], 9)
        self.assertEqual(row["p90"], {"lower": 1600, "upper": None})
        report = summarize([row])
        self.assertEqual(report["p50"]["verdict"], "supported_by_lower_bound")
        self.assertEqual(report["p90"]["verdict"], "unresolved")

    def test_diagonal_and_empty_windows(self):
        grid = [None] * 16
        grid[5] = grid[10] = 1
        row = estimate(grid, 4, 1, 8)
        self.assertTrue(row["eligible"])
        self.assertEqual(row["p90"], {"lower": 64, "upper": 64})
        empty = estimate([None] * 16, 4, 1, 8)
        self.assertEqual(summarize([empty])["p50"]["verdict"], "unresolved")
        self.assertEqual(summarize([empty, row])["p50"]["verdict"], "below_target")
        with self.assertRaises(ValueError):
            estimate([], 4, 1, 8)


if __name__ == "__main__":
    unittest.main()
