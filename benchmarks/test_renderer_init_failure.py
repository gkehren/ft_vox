"""Run a built program from folders with damaged resources (issue #579).

Renderer initialization must fail with a clear message and a normal exit code,
whatever stage it stops at. Usage: script.py EXE EXIT_CODE [EXE ARGS...]
Exits with 77 (CTest skip) when the machine has no usable Vulkan device.
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

RESOURCES = Path(__file__).resolve().parents[1] / "ressources"
# Shaders are looked up in the working directory first, so a damaged file there
# stops the renderer at the stage that loads it. Ordered by stage.
STAGES = ["textures", "composite.frag.spv", "skybox.frag.spv", "mob.frag.spv", "item.frag.spv",
          "terrain.frag.spv", "water.frag.spv"]


def main():
    exe, expected, args = str(Path(sys.argv[1]).resolve()), int(sys.argv[2]), sys.argv[3:]
    failures = 0
    # The game keeps complete resources next to its binary and uses those.
    stages = STAGES[1:] if (Path(exe).parent / "ressources" / "textures").exists() else STAGES
    for stage in stages:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder) / "ressources"
            (root / "shaders" / "spv").mkdir(parents=True)
            if stage == "textures":
                expected_text = "exture"
            else:
                expected_text = "Invalid SPIR-V file size"
                for item in RESOURCES.iterdir():
                    if item.name != "shaders":
                        (shutil.copytree if item.is_dir() else shutil.copy)(item, root / item.name)
                (root / "shaders" / "spv" / stage).write_bytes(b"bad")
            run = subprocess.run([exe, *args], cwd=folder, text=True, capture_output=True, timeout=120,
                                 errors="replace", env={**os.environ, "FT_VOX_VALIDATION": "1"})
        output = run.stdout + run.stderr
        if run.returncode == 77:
            print("SKIP:", output.strip().splitlines()[-1])
            return 77
        problems = []
        if run.returncode != expected:
            problems.append(f"exit code {run.returncode}, expected {expected}")
        if expected_text not in output or (stage != "textures" and stage not in output):
            problems.append("the error message is missing")
        if "VUID-" in output:
            problems.append("Vulkan validation errors")
        print(f"{'FAIL' if problems else 'ok'}: {stage}", *problems)
        if problems:
            print(output[-2000:])
            failures += 1
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
