"""Synthetic checks for the Phase C relief measurements."""
import csv
import tempfile
import unittest
from pathlib import Path

from worldgen_relief import measure, summit_and_span


class ReliefMetrics(unittest.TestCase):
    def test_equal_peaks_and_plateaus(self):
        self.assertEqual(summit_and_span([160, 120, 160] + [100] * 6, 3), (40, 0))
        self.assertEqual(summit_and_span([160, 160, 160] + [100] * 6, 3), (0, 2))
        self.assertEqual(summit_and_span([130] * 9, 3), (0, 2))

    def test_multiple_saddles(self):
        # 170 joins 180 at 150, then the 160 peak joins at 110.
        self.assertEqual(summit_and_span([180, 150, 170, 110, 160] + [90] * 20, 5),
                         (50, 2))

    def test_window_edge_and_isolated_high_ground(self):
        # The edge peak survives, with no inferred parent beyond the crop.
        self.assertEqual(summit_and_span([180] + [90] * 8, 3), (0, 0))
        self.assertEqual(summit_and_span([90] * 11 + [140] * 3 + [90] * 11, 5),
                         (0, 2))

    def test_saddle(self):
        # The lower summit at 160 joins the 180 summit through a 120 saddle.
        self.assertEqual(summit_and_span([180, 120, 160, 140, 110, 150, 100, 100, 100], 3),
                         (40, 1))

    def test_diagonals_and_row_wrap_do_not_connect(self):
        self.assertEqual(summit_and_span([0, 0, 150, 160, 0, 0, 0, 170, 0], 3),
                         (160, 0))

    def test_valley_and_stride(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "samples.csv"
            with path.open("w", newline="") as out:
                writer = csv.writer(out)
                writer.writerow(["x", "z", "post_erosion_height"])
                for z in range(32):
                    for x in range(32):
                        writer.writerow([2 * x - 32, 2 * z, 130 + abs(x - 16)])
            values = measure(path)
            self.assertEqual(values["valley95"], 8)
            self.assertEqual(values["slope95"], 0.5)
            self.assertEqual(values["relief95"], 16)
            self.assertEqual(values["span"], 62)
            self.assertEqual(values["steep_pct"], 0)
            with path.open("a") as out:
                out.write("0,0,100\n")
            with self.assertRaises(ValueError):
                measure(path)


if __name__ == "__main__":
    unittest.main()
