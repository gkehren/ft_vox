#!/usr/bin/env python3
"""Regression tests for build-system hardening (issue #498).

Covers:
  1. GenerateFrameUboGlsl.cmake accepts the real FrameUBO.hpp and fails closed
     on multi-member lines, missing struct start, and missing closing brace.
  2. GenerateBuildInfo.cmake is idempotent on unchanged git state (no rewrite /
     mtime bump from volatile BUILD_UTC).
  3. Makefile enforces USE_VCPKG=1 failure, passes -DFT_VOX_DEP_MODE=vcpkg,
     handles multi-config builds/tests, and selects ARM/Intel/user MoltenVK ICD.
  4. install_dep.sh updates apt metadata before probing libsdl3-dev and does
     not swallow required package install failures.
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
CMAKE_EXE = shutil.which("cmake") or "cmake"


class BuildHardeningTests(unittest.TestCase):
    def _run_frame_ubo(self, hpp_path: Path, out_path: Path) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [
                CMAKE_EXE,
                f"-DFT_VOX_FRAME_UBO_HPP={hpp_path}",
                f"-DFT_VOX_FRAME_UBO_GLSL_OUT={out_path}",
                "-P",
                str(REPO_ROOT / "cmake" / "GenerateFrameUboGlsl.cmake"),
            ],
            capture_output=True,
            text=True,
        )

    def test_frame_ubo_accepts_real_header(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "frame_ubo.inc.glsl"
            res = self._run_frame_ubo(REPO_ROOT / "src" / "Renderer" / "FrameUBO.hpp", out)
            self.assertEqual(res.returncode, 0, res.stderr)
            text = out.read_text(encoding="utf-8")
            self.assertIn("uniform FrameUBO", text)
            self.assertIn("mat4 view;", text)
            self.assertIn("vec4 waterGrid[289];", text)
            self.assertIn("} frame;", text)

    def test_frame_ubo_rejects_two_members_on_one_line(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            hpp = Path(tmp) / "FrameUBO.hpp"
            out = Path(tmp) / "frame_ubo.inc.glsl"
            body = "\n".join(
                ["struct FrameUBO", "{"]
                + [f"  glm::vec4 f{i};" for i in range(12)]
                + ["  glm::vec4 a; glm::mat4 b;", "};"]
            )
            hpp.write_text(body, encoding="utf-8")
            res = self._run_frame_ubo(hpp, out)
            self.assertNotEqual(res.returncode, 0)
            self.assertFalse(out.exists())

    def test_frame_ubo_rejects_missing_struct_start(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            hpp = Path(tmp) / "FrameUBO.hpp"
            out = Path(tmp) / "frame_ubo.inc.glsl"
            hpp.write_text("struct Other\n{\n  glm::vec4 a;\n};\n", encoding="utf-8")
            res = self._run_frame_ubo(hpp, out)
            self.assertNotEqual(res.returncode, 0)
            self.assertFalse(out.exists())

    def test_frame_ubo_rejects_missing_closing_brace(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            hpp = Path(tmp) / "FrameUBO.hpp"
            out = Path(tmp) / "frame_ubo.inc.glsl"
            body = "\n".join(["struct FrameUBO", "{"] + [f"  glm::vec4 f{i};" for i in range(12)])
            hpp.write_text(body, encoding="utf-8")
            res = self._run_frame_ubo(hpp, out)
            self.assertNotEqual(res.returncode, 0)
            self.assertFalse(out.exists())

    def test_build_info_idempotent_on_unchanged_git_state(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "BuildInfo.inc"
            cmd = [
                CMAKE_EXE,
                f"-DFT_VOX_SOURCE_DIR={REPO_ROOT}",
                f"-DFT_VOX_BUILD_INFO_OUT={out}",
                "-P",
                str(REPO_ROOT / "cmake" / "GenerateBuildInfo.cmake"),
            ]
            r1 = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(r1.returncode, 0, r1.stderr)
            content1 = out.read_bytes()
            mtime1 = out.stat().st_mtime_ns
            time.sleep(1.1)
            r2 = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(r2.returncode, 0, r2.stderr)
            self.assertEqual(out.read_bytes(), content1)
            self.assertEqual(out.stat().st_mtime_ns, mtime1)

    def test_makefile_hardening_and_moltenvk_fallback(self) -> None:
        makefile = (REPO_ROOT / "Makefile").read_text(encoding="utf-8")
        self.assertIn("$(error USE_VCPKG=1 but no vcpkg toolchain found", makefile)
        self.assertIn("-DFT_VOX_DEP_MODE=vcpkg", makefile)
        self.assertIn("--config $(BUILD_TYPE)", makefile)
        self.assertIn("ctest -C $(BUILD_TYPE)", makefile)

        sh = shutil.which("sh")
        if not sh and os.name == "nt":
            for candidate in (
                r"C:\Program Files\Git\bin\sh.exe",
                r"C:\Program Files\Git\usr\bin\sh.exe",
            ):
                if Path(candidate).is_file():
                    sh = candidate
                    break
        if not sh:
            bash = shutil.which("bash")
            if bash and "system32" not in bash.lower():
                sh = bash
        if not sh:
            self.skipTest("no POSIX sh available for MoltenVK fallback test")

        with tempfile.TemporaryDirectory() as tmp:
            arm = Path(tmp) / "arm.json"
            intel = Path(tmp) / "intel.json"
            # Use relative paths with cwd=tmp so the snippet works identically
            # under POSIX sh, Git Bash/MSYS, and WSL bash.
            snippet = (
                'if [ -z "${VK_ICD_FILENAMES+x}" ]; then '
                'if [ -f "./arm.json" ]; then export VK_ICD_FILENAMES="./arm.json"; '
                'elif [ -f "./intel.json" ]; then export VK_ICD_FILENAMES="./intel.json"; fi; '
                'fi; printf "%s" "${VK_ICD_FILENAMES-UNSET}"'
            )

            # Unset + neither present
            env = {k: v for k, v in os.environ.items() if k != "VK_ICD_FILENAMES"}
            r = subprocess.run([sh, "-c", snippet], cwd=tmp, env=env, capture_output=True, text=True)
            self.assertEqual(r.stdout, "UNSET")

            # Unset + Intel only
            intel.write_text("{}", encoding="utf-8")
            r = subprocess.run([sh, "-c", snippet], cwd=tmp, env=env, capture_output=True, text=True)
            self.assertEqual(r.stdout, "./intel.json")

            # Unset + both present -> ARM wins
            arm.write_text("{}", encoding="utf-8")
            r = subprocess.run([sh, "-c", snippet], cwd=tmp, env=env, capture_output=True, text=True)
            self.assertEqual(r.stdout, "./arm.json")

            # User override preserved
            env_user = dict(env, VK_ICD_FILENAMES="/custom/icd.json")
            r = subprocess.run([sh, "-c", snippet], cwd=tmp, env=env_user, capture_output=True, text=True)
            self.assertEqual(r.stdout, "/custom/icd.json")

        # Verify Makefile itself uses the unset check (${VK_ICD_FILENAMES+x}) and elif intel path
        self.assertIn("${VK_ICD_FILENAMES+x}", makefile)
        self.assertIn("/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json", makefile)
        self.assertIn("/usr/local/etc/vulkan/icd.d/MoltenVK_icd.json", makefile)

    def test_install_dep_sh_updates_before_probe_and_fails_loudly(self) -> None:
        script = (REPO_ROOT / "install_dep.sh").read_text(encoding="utf-8")
        update_pos = script.find("sudo apt-get update")
        probe_pos = script.find("apt-cache show libsdl3-dev")
        self.assertGreater(update_pos, 0)
        self.assertGreater(probe_pos, update_pos, "apt-get update must run before apt-cache show libsdl3-dev")
        self.assertNotRegex(script, re.compile(r"apt-get install[^\n]*\|\|\s*\{"))
        self.assertNotRegex(script, re.compile(r"zypper install[\s\S]{0,120}\|\|\s*true"))


if __name__ == "__main__":
    unittest.main()
