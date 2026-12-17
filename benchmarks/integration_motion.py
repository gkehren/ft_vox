"""Build the opt-in A/I review reel from integration_motion outputs (Pillow + ffmpeg)."""
import argparse
import csv
from pathlib import Path
import subprocess

from PIL import Image, ImageDraw, ImageFont

ROUTES = """mountains forest dry dawn clouds river lake coast underwater_deep
water_cave_lava sunset midnight flight held_west held_east""".split()
TIERS = ("Low", "Medium", "High", "Cinematic")
SIZE = 640, 360
FRAMES = 96


def validate(before, after):
    routes = []
    for root in (before, after):
        with (root / "routes.csv").open(newline="", encoding="utf-8") as file:
            rows = list(csv.DictReader(file))
        if [r["scene"] for r in rows] != ROUTES:
            raise ValueError(f"{root}: incomplete or reordered routes")
        for row in rows:
            if not row.get("voxels") or None in row.values():
                raise ValueError(f"{root}: missing fixture or pose")
        routes.append(rows)
    if routes[0] != routes[1]:
        raise ValueError("route, voxel checksum or pose mismatch")
    return routes[0]


def frame(root, name, tier, index):
    path = root / name / str(tier) / f"{index}.png"
    with Image.open(path) as image:
        if image.size != SIZE:
            raise ValueError(f"{path}: wrong extent")
        return image.convert("RGB")


def label(image, x, y, text):
    ImageDraw.Draw(image).text((x + 12, y + 6), text, font=ImageFont.load_default(size=17), fill="white")


def render(before, after, out):
    routes = validate(before, after)
    out.mkdir(exist_ok=True, parents=True)
    command = ["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24",
               "-s", "1280x392", "-r", "24", "-i", "-", "-c:v", "libx264", "-crf", "17",
               "-pix_fmt", "yuv420p", "-movflags", "+faststart", str(out / "comparison.mp4")]
    with subprocess.Popen(command, stdin=subprocess.PIPE) as encoder:
        for route in routes:
            name = route["scene"]
            sheet = Image.new("RGB", (1280, 4 * 392), "#142030")
            for i in range(FRAMES):
                pair = Image.new("RGB", (1280, 392), "#142030")
                for x, root, side in ((0, before, "Phase A"), (640, after, "V2")):
                    still = frame(root, name, 2, i)
                    pair.paste(still, (x, 32))
                    title = f"{side}   /   {name}   /   seed {route['seed']}"
                    label(pair, x, 0, f"{title}   /   High   /   {i:02}")
                    if i == 0:
                        for tier, quality in enumerate(TIERS):
                            label(sheet, x, tier * 392, f"{title}   /   {quality}")
                            sheet.paste(frame(root, name, tier, 0), (x, tier * 392 + 32))
                encoder.stdin.write(pair.tobytes())
            sheet.save(out / f"{name}.jpg", quality=94, subsampling=0)
        encoder.stdin.close()
        if encoder.wait():
            raise RuntimeError("ffmpeg failed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("before", "after", "out"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    render(args.before, args.after, args.out)
