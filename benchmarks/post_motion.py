"""Compare two ft_vox_visual_tests --scene post_motion directories (NumPy, Pillow)."""
import argparse
from pathlib import Path

import numpy as np
from PIL import Image


def measure(directory):
    frames = []
    for index in range(48):
        with Image.open(directory / f"{index}.png") as image:
            frames.append(np.asarray(image.convert("L"), dtype=np.float32))
    frames = np.stack(frames)
    acceleration = np.diff(frames, n=2, axis=0)
    return np.sqrt(np.mean(acceleration**2)), np.abs(np.diff(frames, axis=2)).mean()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    args = parser.parse_args()
    print("scene,rms_before,rms_after,horizontal_gradient_before,horizontal_gradient_after")
    for scene in ("aa_silhouette", "cascade_transition", "cave_emissive", "sunset", "water_shore"):
        rms_a, grad_a = measure(args.before / scene)
        rms_b, grad_b = measure(args.after / scene)
        print(f"{scene},{rms_a:.3f},{rms_b:.3f},{grad_a:.3f},{grad_b:.3f}")


if __name__ == "__main__":
    main()
