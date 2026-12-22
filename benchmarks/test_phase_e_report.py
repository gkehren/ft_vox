#!/usr/bin/env python3
"""Regression tests for benchmarks/phase_e_report.py fail-closed checks (issue #501)."""

from __future__ import annotations

import copy
import csv
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import phase_e_report as report  # noqa: E402


def make_side(directory: Path, manifest: dict, rows: list[dict]) -> None:
    directory.mkdir(parents=True, exist_ok=True)
    (directory / "baseline_manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
    with (directory / "baseline.csv").open("w", encoding="utf-8", newline="") as handle:
        writer = csv.DictWriter(
            handle,
            fieldnames=["width", "height", "scene", "tier", "local_bytes", "metric", "n", "p50", "p95", "p99"],
        )
        writer.writeheader()
        writer.writerows(rows)


def base_manifest() -> dict:
    return {
        "build": "Release",
        "validation": False,
        "gpu": "TestGPU",
        "driver": "1.0",
        "extent": [1920, 1080],
        "pack_crc32": 12345,
        "warmup": 10,
        "samples": 50,
        "compiler_version": "19.0",
        "flags": "/O2",
        "views": [
            {
                "scene": "meadow",
                "tier": 1,
                "fixture": "meadow-vox1-1",
                "eye": [0, 80, 0],
                "yaw": 0,
                "pitch": 0,
                "fov": 80,
                "seed": 42,
                "radius": 5,
                "time": 12,
                "day": 0.5,
                "exposure": 1.0,
                "underwater": False,
                "graphics": {"ssaoEnabled": True},
                "distance": [192, 512, 160, 280],
                "water_draws": 0,
                "opaque_indices": 600,
            }
        ],
    }


def base_rows() -> list[dict]:
    return [
        {
            "width": "1920",
            "height": "1080",
            "scene": "meadow",
            "tier": "1",
            "local_bytes": "100",
            "metric": "GPU Frame",
            "n": "50",
            "p50": "1.0",
            "p95": "1.2",
            "p99": "1.5",
        }
    ]


class PhaseEReportTests(unittest.TestCase):
    def test_valid_pair_writes_csv(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            out = root / "out.csv"
            make_side(root / "p-before-1080", base_manifest(), base_rows())
            make_side(root / "p-after-1080", base_manifest(), base_rows())
            rc = report.main(["--root", str(root), "--prefix", "p", "--pair0", "1080", "--repeats", "0", "--out", str(out)])
            self.assertEqual(rc, 0)
            self.assertTrue(out.is_file())
            self.assertEqual(len(out.read_text(encoding="utf-8").splitlines()), 2)

    def test_rejects_missing_pair_and_empty_capture_set(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            out = root / "out.csv"
            rc = report.main(["--root", str(root), "--prefix", "p", "--pair0", "1080", "--repeats", "0", "--out", str(out)])
            self.assertEqual(rc, 1)
            self.assertFalse(out.exists())

            rc_empty = report.main(["--root", str(root), "--prefix", "p", "--pair0", "--repeats", "0", "--out", str(out)])
            self.assertEqual(rc_empty, 1)
            self.assertFalse(out.exists())

    def test_rejects_manifest_and_view_mismatches(self) -> None:
        cases = [
            ("manifest", "build", "Debug"),
            ("manifest", "validation", True),
            ("view", "radius", 8),
            ("view", "fov", 95),
            ("view", "exposure", 2.0),
        ]
        for scope, key, val in cases:
            with self.subTest(scope=scope, key=key), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                out = root / "out.csv"
                after = copy.deepcopy(base_manifest())
                if scope == "manifest":
                    after[key] = val
                else:
                    after["views"][0][key] = val
                make_side(root / "p-before-1080", base_manifest(), base_rows())
                make_side(root / "p-after-1080", after, base_rows())
                rc = report.main(["--root", str(root), "--prefix", "p", "--pair0", "1080", "--repeats", "0", "--out", str(out)])
                self.assertEqual(rc, 1)
                self.assertFalse(out.exists())


if __name__ == "__main__":
    unittest.main()
