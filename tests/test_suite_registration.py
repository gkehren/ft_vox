#!/usr/bin/env python3
"""Ensure every Python test suite under tests/ and benchmarks/ is registered in CTest
or explicitly allowlisted as a manual driver (issue #499)."""

from __future__ import annotations

import pathlib
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent

# Intentionally manual drivers requiring live GPUs / multi-client interactive setup.
MANUAL_ALLOWLIST = {
    "tests/test_hosted_closure_native.py": "Opt-in physical-GPU closure driver with two native clients and one hosted child",
    "tests/test_multiplayer_join_native.py": "Opt-in native smoke for in-process client joins and projection teardown",
}


class TestSuiteRegistration(unittest.TestCase):
    def test_all_python_suites_registered_or_allowlisted(self) -> None:
        cmake_text = (REPO_ROOT / "tests" / "CMakeLists.txt").read_text(encoding="utf-8")
        missing: list[str] = []
        for directory in ("tests", "benchmarks"):
            for path in sorted((REPO_ROOT / directory).glob("test_*.py")):
                rel = path.relative_to(REPO_ROOT).as_posix()
                if rel in MANUAL_ALLOWLIST:
                    continue
                if path.name not in cmake_text and path.stem not in cmake_text:
                    missing.append(rel)
        self.assertEqual(
            missing,
            [],
            f"Unregistered Python test suite(s) — register in tests/CMakeLists.txt or document in MANUAL_ALLOWLIST: {missing}",
        )

    def test_allowlist_entries_exist(self) -> None:
        for rel in MANUAL_ALLOWLIST:
            self.assertTrue((REPO_ROOT / rel).is_file(), f"Stale MANUAL_ALLOWLIST entry: {rel}")


if __name__ == "__main__":
    unittest.main()
