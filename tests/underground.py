"""Compare test_terrain --underground exports. Requires numpy, scipy and Pillow."""
import argparse
import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy import ndimage as nd


def read(path):
    records = np.fromfile(path, np.uint8).reshape(6, 12, 12, 16, 16, 258)
    return records.transpose(0, 1, 3, 2, 4, 5).reshape(6, 192, 192, 258)


def report(paths):
    counts = np.zeros((5, 9), dtype=np.int64)
    faces = np.zeros(2, dtype=np.int64)
    samples = []
    wet = 0
    entrances = 0
    for path in paths:
        for i, data in enumerate(read(path)):
            rock = data[:, :, 1]
            voxels = data[:, :, 2:]
            z, x, y = np.where(voxels >= 4)
            np.add.at(counts, (rock[z, x], voxels[z, x, y] - 4), 1)
            counts[:, 8] += np.bincount(rock.ravel(), minlength=5)
            # Includes deep ocean columns. Exclude only the outer window rim,
            # keeping every internal chunk seam in the five-face check.
            water = voxels[1:-1, 1:-1, 1:37] == 2
            wet += water.sum()
            for neighbor in (voxels[1:-1, 1:-1, :36], voxels[2:, 1:-1, 1:37],
                             voxels[:-2, 1:-1, 1:37], voxels[1:-1, 2:, 1:37],
                             voxels[1:-1, :-2, 1:37]):
                if np.any(water & ((neighbor == 1) | (neighbor == 3))):
                    raise ValueError(f"{path} window {i} has unsupported water")
            # Fixed elevation band excludes the lava table. Count dry
            # 2-high positions, then chambers with 9-block cubic clearance.
            air = voxels[:, :, 12:48] == 1
            clearance = air[:, :, :-1] & air[:, :, 1:]
            labels, n = nd.label(clearance)
            # Require a straight open shaft to sky at Y46 and a connected
            # route to Y24. This deliberately misses winding entrances.
            sky = (voxels[:, :, 46:] == 1).all(axis=2)
            entrances += np.count_nonzero(sky & (labels[:, :, -1] != 0) &
                                          np.isin(labels[:, :, -1], labels[:, :, 12]))
            sizes = np.bincount(labels.ravel())[1:]
            chambers, m = nd.label(nd.minimum_filter(air.astype(np.uint8), 9, mode="constant"))
            volumes = np.bincount(chambers.ravel())[1:]
            largest = sizes.max(initial=0)
            samples.append((n, largest, largest / max(1, sizes.sum()), m, volumes.max(initial=0)))
            print(path, i, *np.round(samples[-1], 3))
            for axis in range(3):
                changes = np.diff(air, axis=axis).swapaxes(0, axis)[:-1]
                for parity in range(2):
                    faces[parity] += changes[parity::2].sum()
    print("supported water", wet, "sky columns linked to Y24", entrances)
    print("median components, largest, share, chamber cores, largest core",
          np.median(samples, axis=0))
    print("even/odd air transitions", faces)
    print("ore blocks per chunk, final column = chunk equivalents")
    for row in [*counts, counts.sum(axis=0)]:
        print(*np.round(row[:8] * 256 / row[8], 2), row[8] / 256)


def atlas(before, after, dest):
    palette = np.array([[43, 48, 62], [232, 223, 199], [53, 161, 206],
                        [236, 100, 54]] + [[248, 193, 57]] * 8, np.uint8)
    image = Image.new("RGB", (1224, 884), "#141825")
    draw = ImageDraw.Draw(image)
    font = ImageFont.load_default(size=20)
    for left, path, title in [(24, before, "v10"), (624, after, "v11")]:
        data = read(path)[0, :, :, 2:]
        draw.text((left, 18), title + "   /   Y 24   +   Z -21", font=font)
        for top, section in [(58, data[:, :, 24]), (652, data[75, :, :64].T[::-1])]:
            panel = Image.fromarray(palette[section])
            image.paste(panel.resize((576, panel.height * 3), Image.Resampling.NEAREST),
                        (left, top))
    draw.text((24, 852), "Seed 1337    X/Z -96 to 95    |    Cream air     Blue water     Orange lava     Gold minerals", font=font)
    image.save(dest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", nargs="+", required=True)
    parser.add_argument("--after", nargs="+", required=True)
    parser.add_argument("--out", default="underground.png")
    args = parser.parse_args()
    report(args.before)
    report(args.after)
    atlas(args.before[0], args.after[0], args.out)
