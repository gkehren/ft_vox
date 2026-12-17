"""Pass the path to ft_vox_visual_tests. Invalid invocations must never open a GPU."""
import argparse
import subprocess
import unittest
from pathlib import Path


class CliTests(unittest.TestCase):
    exe = None

    def setUp(self):
        if self.exe is None:
            self.skipTest("pass the built visual harness path to test_rendering_cli.py")

    def test_usage(self):
        result = subprocess.run([self.exe, "--help"], text=True, capture_output=True)
        self.assertEqual(result.returncode, 0)
        self.assertIn("--rendering-baseline", result.stdout)

    def test_conflicts(self):
        cases = ["--no-bloom", "--ultrawide", "--reverse-presets", "--no-png"]
        cases += ["--rendering-baseline " + opt for opt in (
            "--audit-1440 --ultrawide", "--strict", "--smoke", "--water-audit", "--capture-pan",
            "--update-references", "--refs build/none", "--camera-mode adaptive",
            "--scene invalid", "--out --strict", "--scene", "--worldgen-exploration")]
        cases += ["--rendering-baseline --worldgen-" + opt for opt in
                  "baseline ecology hydrology geology vegetation landmarks underground".split()]
        cases += ["--scene integration_motion " + opt for opt in (
            "--update-references", "--rendering-baseline", "--scene forest", "--water-audit",
            "--capture-pan", "--strict", "--audit-1440", "refs out")]
        for case in cases:
            with self.subTest(case=case):
                result = subprocess.run([self.exe, *case.split()], text=True, capture_output=True)
                self.assertEqual(result.returncode, 1)
                self.assertEqual(result.stdout, "")
                if "--worldgen-" in case:
                    self.assertIn("incompatible --rendering-baseline", result.stderr)
                    self.assertNotIn("unknown", result.stderr)
                else:
                    self.assertRegex(result.stderr, "incompatible|unknown|missing")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    CliTests.exe = parser.parse_args().executable.resolve()
    unittest.main(argv=[__file__])
