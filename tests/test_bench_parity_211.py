#!/usr/bin/env python3
"""Unit tests for zero-baseline delta classification in tests/bench_parity_211.py (issue #501)."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bench_parity_211 as parity  # noqa: E402


class BenchParityDeltaTests(unittest.TestCase):
    def test_zero_to_positive_lower_is_better_triggers_investigate(self) -> None:
        delta_str, worse, exceeds = parity.classify_delta(0.0, 2.0, higher_is_better=False)
        self.assertIn("n/a", delta_str)
        self.assertIn("+2", delta_str)
        self.assertTrue(worse)
        self.assertTrue(exceeds)

    def test_zero_to_negative_higher_is_better_triggers_investigate(self) -> None:
        delta_str, worse, exceeds = parity.classify_delta(0.0, -3.0, higher_is_better=True)
        self.assertIn("n/a", delta_str)
        self.assertIn("-3", delta_str)
        self.assertTrue(worse)
        self.assertTrue(exceeds)

    def test_zero_to_zero_is_not_regression(self) -> None:
        delta_str, worse, exceeds = parity.classify_delta(0.0, 0.0, higher_is_better=False)
        self.assertEqual(delta_str, "n/a (0)")
        self.assertFalse(worse)
        self.assertFalse(exceeds)

    def test_zero_to_positive_higher_is_better_is_improvement(self) -> None:
        delta_str, worse, exceeds = parity.classify_delta(0.0, 5.0, higher_is_better=True)
        self.assertIn("n/a", delta_str)
        self.assertFalse(worse)
        self.assertTrue(exceeds)

    def test_nonzero_baseline_uses_percentage_band(self) -> None:
        delta_str, worse, exceeds = parity.classify_delta(100.0, 108.0, higher_is_better=False)
        self.assertEqual(delta_str, "+8.0%")
        self.assertTrue(worse)
        self.assertTrue(exceeds)

        delta_str2, worse2, exceeds2 = parity.classify_delta(100.0, 102.0, higher_is_better=False)
        self.assertEqual(delta_str2, "+2.0%")
        self.assertTrue(worse2)
        self.assertFalse(exceeds2)


if __name__ == "__main__":
    unittest.main()
