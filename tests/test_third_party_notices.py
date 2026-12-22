#!/usr/bin/env python3
"""Audit that declared external dependencies are documented in THIRD_PARTY_NOTICES.md.

Covers issue #500:
  1. Every dependency declared in vcpkg.json (both string entries and
     {"name": ...} objects) is referenced in THIRD_PARTY_NOTICES.md.
  2. Every FetchContent_Declare(<name> ...) in cmake/Dependencies.cmake is
     referenced in THIRD_PARTY_NOTICES.md along with its pinned GIT_TAG.
  3. glslang is explicitly documented as a build-only tool.
  4. CMakeLists.txt installs THIRD_PARTY_NOTICES.md.
"""

from __future__ import annotations

import json
import re
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent


def parse_vcpkg_dependencies(vcpkg_path: Path) -> list[str]:
    data = json.loads(vcpkg_path.read_text(encoding="utf-8"))
    deps: list[str] = []
    for entry in data.get("dependencies", []):
        if isinstance(entry, str):
            deps.append(entry)
        elif isinstance(entry, dict) and isinstance(entry.get("name"), str):
            deps.append(entry["name"])
        else:
            raise AssertionError(f"Unsupported vcpkg dependency entry: {entry!r}")
    return deps


def parse_fetchcontent_declarations(cmake_path: Path) -> list[tuple[str, str]]:
    text = cmake_path.read_text(encoding="utf-8")
    pattern = re.compile(
        r"FetchContent_Declare\s*\(\s*([A-Za-z0-9_.-]+)(.*?)\)",
        re.DOTALL,
    )
    results: list[tuple[str, str]] = []
    for match in pattern.finditer(text):
        name = match.group(1)
        body = match.group(2)
        tag_match = re.search(r"GIT_TAG\s+([0-9a-fA-F]{7,40}|[^\s)#]+)", body)
        git_tag = tag_match.group(1) if tag_match else ""
        results.append((name, git_tag))
    return results


class ThirdPartyNoticesTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.notices = (REPO_ROOT / "THIRD_PARTY_NOTICES.md").read_text(encoding="utf-8")
        cls.notices_lower = cls.notices.lower()
        cls.vcpkg_deps = parse_vcpkg_dependencies(REPO_ROOT / "vcpkg.json")
        cls.fetch_deps = parse_fetchcontent_declarations(
            REPO_ROOT / "cmake" / "Dependencies.cmake"
        )

    def test_vcpkg_dependencies_present(self) -> None:
        self.assertTrue(self.vcpkg_deps, "Expected at least one vcpkg dependency")
        missing = [d for d in self.vcpkg_deps if d.lower() not in self.notices_lower]
        self.assertEqual(
            missing,
            [],
            f"vcpkg.json dependencies missing from THIRD_PARTY_NOTICES.md: {missing}",
        )

    def test_fetchcontent_dependencies_and_pins_present(self) -> None:
        self.assertTrue(self.fetch_deps, "Expected at least one FetchContent_Declare")
        missing_names: list[str] = []
        missing_pins: list[str] = []
        for name, git_tag in self.fetch_deps:
            if name.lower() not in self.notices_lower:
                missing_names.append(name)
            if git_tag and git_tag.lower() not in self.notices_lower:
                missing_pins.append(f"{name} ({git_tag})")
        self.assertEqual(
            missing_names,
            [],
            f"FetchContent dependencies missing from THIRD_PARTY_NOTICES.md: {missing_names}",
        )
        self.assertEqual(
            missing_pins,
            [],
            f"FetchContent GIT_TAG pins missing from THIRD_PARTY_NOTICES.md: {missing_pins}",
        )

    def test_glslang_marked_build_only(self) -> None:
        match = re.search(r"^.*glslang.*$", self.notices, re.IGNORECASE | re.MULTILINE)
        self.assertIsNotNone(match, "glslang entry not found in THIRD_PARTY_NOTICES.md")
        section_idx = self.notices_lower.find("glslang")
        window = self.notices_lower[max(0, section_idx - 100) : section_idx + 400]
        self.assertIn(
            "build-only",
            window,
            "glslang must be explicitly documented as a build-only tool",
        )

    def test_cmake_installs_third_party_notices(self) -> None:
        cmake_lists = (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        install_match = re.search(
            r"install\s*\(\s*FILES\b[^)]*THIRD_PARTY_NOTICES\.md[^)]*\)",
            cmake_lists,
            re.DOTALL,
        )
        self.assertIsNotNone(
            install_match,
            "CMakeLists.txt must install THIRD_PARTY_NOTICES.md",
        )


if __name__ == "__main__":
    unittest.main()
