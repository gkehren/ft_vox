#!/usr/bin/env python3
"""Negative and positive fixture tests for tests/check_gpu_workflow.py (issue #499)."""

from __future__ import annotations

import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import check_gpu_workflow as guard  # noqa: E402

GOOD_GPU = """
name: gpu-validation
on:
  workflow_dispatch:
    inputs:
      visual_mode:
        type: string
permissions:
  contents: read
jobs:
  gpu-linux:
    if: github.event_name == 'workflow_dispatch' && github.ref == 'refs/heads/main'
    runs-on: [self-hosted, linux, gpu]
    steps:
      - uses: actions/checkout@v5
        with:
          persist-credentials: false
      - run: echo ok
"""

GOOD_CPU = """
name: cpu-boundary
on:
  push:
    branches: [main]
  pull_request:
    branches: [main]
"""


class GpuWorkflowGuardTests(unittest.TestCase):
    def test_valid_workflows_pass(self) -> None:
        self.assertEqual(guard.check_workflows(GOOD_GPU, GOOD_CPU), [])

    def test_rejects_workflow_call(self) -> None:
        bad = GOOD_GPU.replace("  workflow_dispatch:", "  workflow_call:\n  workflow_dispatch:")
        violations = guard.check_workflows(bad, GOOD_CPU)
        self.assertTrue(any("workflow_call" in v for v in violations), violations)

    def test_rejects_merge_group(self) -> None:
        bad = GOOD_GPU.replace("  workflow_dispatch:", "  merge_group:\n  workflow_dispatch:")
        violations = guard.check_workflows(bad, GOOD_CPU)
        self.assertTrue(any("merge_group" in v for v in violations), violations)

    def test_rejects_workflow_run(self) -> None:
        bad = GOOD_GPU.replace("  workflow_dispatch:", "  workflow_run:\n  workflow_dispatch:")
        violations = guard.check_workflows(bad, GOOD_CPU)
        self.assertTrue(any("workflow_run" in v for v in violations), violations)

    def test_rejects_id_token_write(self) -> None:
        bad = GOOD_GPU.replace("  contents: read", "  contents: read\n  id-token: write")
        violations = guard.check_workflows(bad, GOOD_CPU)
        self.assertTrue(any("id-token" in v for v in violations), violations)

    def test_rejects_job_level_permissions_write(self) -> None:
        bad = GOOD_GPU.replace(
            "    runs-on:",
            "    permissions:\n      contents: write\n    runs-on:",
        )
        violations = guard.check_workflows(bad, GOOD_CPU)
        self.assertTrue(any("permissions override" in v for v in violations), violations)

    def test_rejects_missing_event_name_condition(self) -> None:
        bad = GOOD_GPU.replace("github.event_name == 'workflow_dispatch' && ", "")
        violations = guard.check_workflows(bad, GOOD_CPU)
        self.assertTrue(any("workflow_dispatch" in v for v in violations), violations)

    def test_rejects_commented_out_persist_credentials(self) -> None:
        bad = GOOD_GPU.replace(
            "          persist-credentials: false",
            "          # persist-credentials: false",
        )
        violations = guard.check_workflows(bad, GOOD_CPU)
        self.assertTrue(any("persist-credentials" in v for v in violations), violations)

    def test_rejects_commented_out_main_ref_guard(self) -> None:
        bad = GOOD_GPU.replace(
            "    if: github.event_name == 'workflow_dispatch' && github.ref == 'refs/heads/main'",
            "    # if: github.event_name == 'workflow_dispatch' && github.ref == 'refs/heads/main'",
        )
        violations = guard.check_workflows(bad, GOOD_CPU)
        self.assertTrue(any("if:" in v for v in violations), violations)

    def test_rejects_widened_or_condition(self) -> None:
        bad = GOOD_GPU.replace(
            "github.event_name == 'workflow_dispatch' && github.ref == 'refs/heads/main'",
            "github.event_name == 'workflow_dispatch' && github.ref == 'refs/heads/main' || true",
        )
        violations = guard.check_workflows(bad, GOOD_CPU)
        self.assertTrue(any("||" in v for v in violations), violations)


if __name__ == "__main__":
    unittest.main()
