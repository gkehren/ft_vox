"""WG-J5: exercise the analyzer's block raster on the four Phase D anchors."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


# seed, center X/Z, minimum coverage from the generator 11 run
WINDOWS = ((202607, -2962, 1143, 7), (42, 797, -514, 3),
           (-54321, 0, 0, 1), (987654, 1410, -6690, 2))


def measure(terrain: Path) -> bool:
    timeout_s = float(os.environ.get("FT_VOX_SUBPROCESS_TIMEOUT_S", "600"))
    connected = tested = 0
    passed = True
    for seed, x, z, minimum in WINDOWS:
        with tempfile.TemporaryDirectory() as output:
            subprocess.run([str(terrain.resolve()), "--analyze", "--seed", str(seed),
                            "--center", str(x), str(z), "--size", "1024", "--step", "1",
                            "--no-maps", "--out-dir", output],
                           check=True, stdout=subprocess.DEVNULL, timeout=timeout_s)
            report = json.loads((Path(output) / "report.json").read_text(encoding="utf-8"))
        window = report["window"]
        if [window[k] for k in ("seed", "center_x", "center_z", "width", "height",
                                "step_blocks")] != [seed, x, z, 1024, 1024, 1]:
            raise ValueError(f"{seed}: unexpected analyzer window")
        raster = report["hydrology"]["rasterized_water"]
        count = raster["raster_links_tested"]
        ok = raster["raster_links_connected"]
        if type(count) is not int or type(ok) is not int or not 0 <= ok <= count:
            raise ValueError(f"{seed}: invalid link counts")
        print(f"v{report['generator_version']} seed {seed}: {ok}/{count} (minimum {minimum})")
        passed &= (count >= minimum and ok == count
                   and raster["measurement_kind"] == "exact_block_step"
                   and raster["raster_link_connectivity_status"] == "measured"
                   and raster["raster_link_connectivity_pct"] == 100)
        connected += ok
        tested += count
    percentage = f"{100 * connected / tested:.3f}%" if tested else "not measured"
    print(f"R24 supplementary only: {connected}/{tested} ({percentage})")
    return passed


if __name__ == "__main__":
    sys.exit(0 if measure(Path(sys.argv[1])) else 1)
