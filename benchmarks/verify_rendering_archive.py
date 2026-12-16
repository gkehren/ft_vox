"""Verify the original captures against the committed index without extracting files."""
import argparse
import csv
import hashlib
import json
import struct
import zipfile
from pathlib import Path

from check_rendering import MATRICES, require

ROOT = Path(__file__).resolve().parents[1]
INDEX = ROOT / "docs/images/rendering-v2/captures.csv"
MOTION = {"forest", "mountains", "sky", "sunset", "sunset_open", "river_lake",
          "water_shallow_top", "underwater_deep", "cave_emissive"}


def expected_paths():
    for size in (1080, 1440, 3440):
        results = ROOT / "benchmarks/results"
        historical = json.loads((results / f"rendering-v2-{size}_manifest.json").read_text())
        extra = json.loads((results / f"repeat/open{size}/baseline_manifest.json").read_text())
        extent = "x".join(map(str, historical["extent"]))
        for scene in MATRICES[2]:
            campaign = (extra["campaign"] if scene == "sunset_open"
                        else historical["sources"][scene]["run"])
            for tier in range(4) if size == 1080 else [2]:
                for frame in range(9 if scene in MOTION and tier == 2 and size == 1080 else 1):
                    yield (scene, str(tier), extent, str(frame)), campaign


def verify(archive):
    expected = dict(expected_paths())
    with INDEX.open(newline="") as stream, zipfile.ZipFile(archive) as z:
        require(z.read(INDEX.name).splitlines() == INDEX.read_bytes().splitlines(), "index mismatch")
        for row in csv.DictReader(stream):
            scene, tier, extent, frame = (row[k] for k in ("scene", "preset", "extent", "frame"))
            key = scene, tier, extent, frame
            require(expected.pop(key, None) == row["campaign"], f"unexpected source {key}")
            path = f"{extent}/{scene}/{tier}/{frame}.png"
            require(row["path"] == path, f"misplaced {key}")
            data = z.read(path)
            require(data.startswith(b"\x89PNG\r\n\x1a\n") and
                    struct.unpack(">II", data[16:24]) == tuple(map(int, extent.split("x"))),
                    f"incorrect PNG dimensions {path}")
            require(hashlib.sha256(data).hexdigest() == row["sha256"], f"bad hash {path}")
        require(not expected, f"missing frames {list(expected)[:3]}")
        require("gallery.html" in z.namelist(), "missing gallery")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    verify(parser.parse_args().archive)
    print("Capture coverage, campaign IDs, PNG dimensions and SHA-256 verified.")
