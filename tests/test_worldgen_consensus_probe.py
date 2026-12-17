import unittest

from worldgen_consensus_probe import candidate, metrics


class ConsensusTests(unittest.TestCase):
    def setUp(self):
        self.grid = {(x * 64, z * 64): 6 for x in range(-2, 3) for z in range(-2, 3)}

    def test_island_and_boundary_censoring(self):
        self.grid[0, 0] = 7
        self.grid[-128, 0] = 7
        self.assertEqual(metrics(self.grid, 64)["fraction"], 1)
        result = candidate(self.grid, 64)
        self.assertEqual(result[-128, 0], 7)
        self.assertEqual(result[0, 0], 6)
        self.assertEqual(self.grid[0, 0], 7)
        self.assertIsNone(metrics(result, 64)["fraction"])

    def test_tie_connected_rare_water_and_order(self):
        for label in (3, 4, 5, 11, 25, 26, 27, 28, 29, 30):
            self.grid[0, 0] = label
            self.assertEqual(candidate(self.grid, 64), self.grid)
        self.grid[0, 0] = 7
        self.grid[0, 64] = self.grid[64, 0] = 8
        self.assertEqual(candidate(self.grid, 64)[0, 0], 7)
        self.assertEqual(candidate(self.grid, 64), candidate(dict(reversed(list(self.grid.items()))), 64))
        self.grid[0, 64] = 7
        self.assertEqual(candidate(self.grid, 64)[0, 0], 7)


if __name__ == "__main__":
    unittest.main()
