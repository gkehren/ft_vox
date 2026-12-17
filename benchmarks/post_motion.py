"""Measure a paired same-look legacy/revised FXAA post_motion capture."""
import argparse
import csv
import json
from pathlib import Path
import sys

import numpy as np
from PIL import Image


# Normalized regions pin the comparison to difficult features in these
# seeded shots. Full-frame statistics remain available for other changes.
ROIS = {
    "aa_silhouette": ("stair_and_foliage", (0.50, 0.18, 0.96, 0.82)),
    "cascade_transition": ("distant_foliage", (0.28, 0.38, 0.93, 0.93)),
    "cave_emissive": ("emissive_edges", (0.24, 0.38, 0.75, 0.94)),
    "sunset": ("leaf_cutouts", (0.38, 0.49, 0.90, 0.94)),
    "water_shore": ("waterline_glitter", (0.03, 0.39, 0.45, 0.96)),
}


def validate_pair(before, after):
    manifests = [json.loads((directory / "capture.json").read_text(encoding="utf-8"))
                 for directory in (before, after)]
    if not all(isinstance(m, dict) and m.get("schema") == 1 for m in manifests):
        raise ValueError("unsupported post-motion capture schema")
    if [m.pop("kernel", None) for m in manifests] != ["legacy", "revised"]:
        raise ValueError("expected legacy-kernel directory first and revised second")
    a, b = manifests
    differences = sorted(k for k in a.keys() | b.keys() if a.get(k) != b.get(k))
    if differences:
        raise ValueError("captures differ outside the FXAA kernel: " + ", ".join(differences))
    if any(type(a.get(k)) is not int or a[k] < 2 for k in ("width", "height")):
        raise ValueError("invalid post-motion capture dimensions")
    if type(a.get("samples")) is not int or not 3 <= a["samples"] <= 48:
        raise ValueError("invalid post-motion frame count")
    if not isinstance(a.get("scenes"), list):
        raise ValueError("missing post-motion scenes")
    names = [entry.get("name") for entry in a["scenes"] if isinstance(entry, dict)]
    if not names or len(names) != len(a["scenes"]) or len(set(names)) != len(names) or any(
        name not in ROIS for name in names
    ):
        raise ValueError("invalid post-motion scene list")
    return a, names


def load_frames(directory, extent, samples):
    frames = []
    for index in range(samples):
        path = directory / f"{index}.png"
        with Image.open(path) as image:
            if image.format != "PNG" or image.size != extent or image.mode != "RGBA":
                raise ValueError(f"{path}: expected an RGBA PNG at {extent}, got {image.mode} {image.size}")
            frames.append(np.asarray(image.convert("L"), dtype=np.float32))
    return np.stack(frames)


def measure(frames):
    acceleration = np.diff(frames, n=2, axis=0)
    return np.sqrt(np.mean(acceleration**2)), np.abs(np.diff(frames, axis=2)).mean()


def analyses(before, after):
    manifest, names = validate_pair(before, after)
    w, h = manifest["width"], manifest["height"]
    for scene in names:
        a, b = (load_frames(directory / scene, (w, h), manifest["samples"])
                for directory in (before, after))
        roi, box = ROIS[scene]
        x0, y0, x1, y1 = [round(v * s) for v, s in zip(box, (w, h, w, h))]
        if x1 - x0 < 2 or y1 - y0 < 1:
            raise ValueError(f"{scene}: too few pixels for the feature ROI")
        for region, ai, bi in (("full", a, b),
                               (roi, a[:, y0:y1, x0:x1], b[:, y0:y1, x0:x1])):
            rms_a, grad_a = measure(ai)
            rms_b, grad_b = measure(bi)
            yield (scene, region, manifest["samples"], f"{rms_a:.3f}", f"{rms_b:.3f}",
                   f"{grad_a:.3f}", f"{grad_b:.3f}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    args = parser.parse_args()
    try:
        # Validate all scenes before emitting any usable-looking partial rows.
        rows = list(analyses(args.before, args.after))
    except (OSError, ValueError, TypeError) as error:
        parser.error(str(error))
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(("scene", "region", "frames", "rms_legacy", "rms_revised",
                     "horizontal_detail_legacy", "horizontal_detail_revised"))
    writer.writerows(rows)


if __name__ == "__main__":
    main()
